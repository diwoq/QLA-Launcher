"""Prepare the signed launcher feed from reviewed native binaries."""
import argparse
import hashlib
import gzip
import io
import tarfile
import json
from pathlib import Path
import re
from package import pack
from signing import unlock, public_hex

targets = ("windows-x86_64", "windows-arm64", "linux-x86_64", "linux-arm64")


def prepare(source, out, version, serial, public, key=None, require_all=False):
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version) or serial < 1:
        raise ValueError("Invalid launcher version or serial")
    public = public.encode() if isinstance(public, str) else public
    platforms = {}
    files = {}
    for system in ("windows", "linux"):
        suffix = ".exe" if system == "windows" else ""
        for arch in ("x64", "arm64"):
            asset = f"qla-launcher-{system}-{arch}{suffix}"
            if not (source/asset).is_file():
                continue
            data = (source/asset).read_bytes()
            if public not in data:
                raise ValueError(f"Wrong public key in {asset}")
            files[asset] = data
            target = system + "-" + ("x86_64" if arch == "x64" else arch)
            info = {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            name = "qla-launcher" + suffix
            platforms[target] = {"launcher": dict(info, asset=asset, files={name: info})}
            if system == "windows":
                archive_name = "qla-launcher-win64.zip" if arch == "x64" else "qla-launcher-win-arm64.zip"
                files[archive_name] = pack({name: data})
            if system == "linux":
                archive = io.BytesIO()
                with gzip.GzipFile(fileobj=archive, mode="wb", mtime=0) as stream:
                    with tarfile.open(fileobj=stream, mode="w") as tar:
                        entry = tarfile.TarInfo(name)
                        entry.size = len(data)
                        entry.mode = 0o755
                        tar.addfile(entry, io.BytesIO(data))
                files[asset + ".tar.gz"] = archive.getvalue()
    if "windows-x86_64" not in platforms:
        raise ValueError("Missing Windows x64 download")
    if require_all and set(platforms) != set(targets):
        raise ValueError("Missing launcher platform")
    manifest = dict(schema=2, product="QLA-Launcher", serial=serial,
                    version=version, platforms=platforms)
    raw = json.dumps(manifest, sort_keys=True).encode()
    files["manifest.json"] = raw
    if key is not None:
        files["manifest.json.sig"] = key.sign(raw)
    out.mkdir()
    for name, data in files.items():
        (out/name).write_bytes(data)
    return manifest


def verify(folder, version, serial, public):
    folder = Path(folder)
    raw = (folder/"manifest.json").read_bytes()
    manifest = json.loads(raw)
    if (manifest.get("schema") != 2 or manifest.get("product") != "QLA-Launcher"
            or manifest.get("version") != version or manifest.get("serial") != serial
            or set(manifest.get("platforms", {})) != set(targets)):
        raise ValueError("Unexpected launcher release")
    public = public.encode() if isinstance(public, str) else public
    expected = {"manifest.json"}
    for target, parts in manifest["platforms"].items():
        item = parts["launcher"]
        asset = item["asset"]
        data = (folder/asset).read_bytes()
        if (hashlib.sha256(data).hexdigest() != item["sha256"] or len(data) != item["size"]
                or public not in data):
            raise ValueError(asset)
        expected.add(asset)
        windows = target.startswith("windows")
        archive = ("qla-launcher-win64.zip" if target == "windows-x86_64" else
                   "qla-launcher-win-arm64.zip" if windows else asset + ".tar.gz")
        expected.add(archive)
        name = "qla-launcher.exe" if windows else "qla-launcher"
        if windows:
            from package import read_archive
            members = read_archive(folder/archive)
        else:
            with tarfile.open(folder/archive) as tar:
                members = {entry.name: tar.extractfile(entry).read() for entry in tar if entry.isfile()}
        if members != {name: data}:
            raise ValueError(archive)
    names = {path.name for path in folder.iterdir()}
    if names - {"manifest.json.sig"} != expected:
        raise ValueError("Unexpected draft assets")
    return raw


def sign_prepared(folder, version, serial, public, unlock_key):
    raw = verify(folder, version, serial, public)
    key = unlock_key()
    if public_hex(key) != public:
        raise ValueError("Signing key does not match the release public key")
    signature = key.sign(raw)
    key.public_key().verify(signature, raw)
    path = Path(folder)/"manifest.json.sig"
    if path.exists():
        raise ValueError("Signature already exists")
    path.write_bytes(signature)
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("version")
    parser.add_argument("serial", type=int)
    parser.add_argument("--public", default="")
    parser.add_argument("--unsigned", action="store_true")
    parser.add_argument("--all-platforms", action="store_true")
    args = parser.parse_args()
    if args.unsigned:
        public = args.public or Path(__file__).resolve().parents[2].joinpath("game-public.hex").read_text().strip()
        prepare(args.source, args.out, args.version, args.serial, public, require_all=args.all_platforms)
    else:
        key = unlock()
        prepare(args.source, args.out, args.version, args.serial, public_hex(key), key, args.all_platforms)
