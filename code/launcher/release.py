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


def prepare(source, out, version, serial, key):
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version) or serial < 1:
        raise ValueError("Invalid launcher version or serial")
    public = public_hex(key).encode()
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
    manifest = dict(schema=2, product="QLA-Launcher", serial=serial,
                    version=version, platforms=platforms)
    raw = json.dumps(manifest, sort_keys=True).encode()
    files["manifest.json"] = raw
    files["manifest.json.sig"] = key.sign(raw)
    out.mkdir()
    for name, data in files.items():
        (out/name).write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("version")
    parser.add_argument("serial", type=int)
    args = parser.parse_args()
    prepare(args.source, args.out, args.version, args.serial, unlock())
