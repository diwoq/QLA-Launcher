"""Build a signed update feed from QLA release archives without publishing it."""
import argparse
import gzip
import re
import hashlib
import io
import json
from pathlib import Path
import tarfile
import zipfile


def digest(data):
    return {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def pack(files):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as archive:
        for name, data in sorted(files.items()):
            archive.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED, 9)
    return buf.getvalue()


def read_archive(path):
    if path.suffix == ".zip":
        with zipfile.ZipFile(path) as archive:
            return {n: archive.read(n) for n in archive.namelist() if not n.endswith("/")}
    with tarfile.open(path) as archive:
        return {f.name: archive.extractfile(f).read() for f in archive if f.isfile()}


def build(version, serial, inputs, out, key, assets_path=None, *, reuse_vm=False):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]{0,63}", version) or not 0 < serial < 2**64:
        raise ValueError("Invalid version or serial")
    out.mkdir(parents=True, exist_ok=True)
    manifest = {"schema": 2, "version": version, "serial": serial, "platforms": {}}
    shared = assets_path.read_bytes() if assets_path else None
    for target, archive, launcher in inputs:
        system, arch = target.split("-")
        windows = system == "windows"
        if target in manifest["platforms"] or system not in ("windows", "linux") or arch not in ("x86_64", "arm64"):
            raise ValueError(target)
        files = read_archive(Path(archive))
        assets = (shared if assets_path else
                  pack(read_archive_bytes(files["baseqz/qla/pak01.pk3"])))
        if shared is not None and assets != shared:
            raise ValueError("Different pak01 contents")
        shared = assets
        files["baseqz/qla/pak01.pk3"] = assets
        vm = "baseqz/qla/iobin.pk3"
        if not reuse_vm:
            files[vm] = pack(read_archive_bytes(files[vm]))
        label = target.replace("x86_64", "x64")
        ext = ".dll" if windows else ".so"
        client = ".exe" if windows else "." + arch
        groups = {
            "engine": ["qla"+client, "qla-vulkan"+client],
            "dependencies": ["SDL3.dll" if windows else "libSDL3.so.0"],
            "renderers": ["qla-"+r+arch+ext for r in ("opengl1", "opengl2", "vulkan")],
        }
        platform = manifest["platforms"][target] = {}

        def emit(component, filename, data, members):
            (out / filename).write_bytes(data)
            platform[component] = dict(asset=filename, **digest(data),
                files={n: digest(b) for n, b in members.items()})

        emit("assets", "pak01.pk3", assets, {"baseqz/qla/pak01.pk3": assets})
        emit("vm", f"iobin-{label}.pk3", files[vm], {vm: files[vm]})
        for component, names in groups.items():
            members = {n: files[n] for n in names}
            emit(component, f"{component}-{label}.zip", pack(members), members)
        manual = {n: files[n] for n in ("COPYING.txt", "README.txt", "q3a/Copy pak0-pak8 here.txt") if n in files}
        for item in platform.values():
            manual.update({n: files[n] for n in item["files"]})
        if windows:
            (out/f"qla-{label}.zip").write_bytes(pack(manual))
        else:
            with gzip.GzipFile(out/f"qla-{label}.tar.gz", "wb", mtime=0) as stream:
                with tarfile.open(fileobj=stream, mode="w") as tar:
                    for name, content in sorted(manual.items()):
                        info = tarfile.TarInfo(name)
                        info.size = len(content)
                        info.mode = 0o755 if name in groups["engine"] else 0o644
                        tar.addfile(info, io.BytesIO(content))
        suffix = ".exe" if windows else ""
        binary = Path(launcher).read_bytes()
        emit("launcher", f"qla-launcher-{label}{suffix}", binary, {"qla-launcher"+suffix: binary})
        if target == "windows-x86_64":
            (out/"qla-launcher-win64.zip").write_bytes(pack({"qla-launcher.exe": binary}))
    data = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode()
    (out / "manifest.json").write_bytes(data)
    if key is not None:
        (out / "manifest.json.sig").write_bytes(key.sign(data))
    elif (out / "manifest.json.sig").exists():
        raise ValueError("Unsigned output must not contain a stale signature")
    return manifest


def read_archive_bytes(data):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        return {n: archive.read(n) for n in archive.namelist() if not n.endswith("/")}
