"""Verify Windows and Linux downloads carry the signed executable and its mode."""
import json
import zipfile
from pathlib import Path
import tarfile
import tempfile
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from release import prepare, public_hex

with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp)
    out = source / "release"
    key = Ed25519PrivateKey.generate()
    for label in ("windows-x64.exe", "windows-arm64.exe", "linux-x64", "linux-arm64"):
        (source / ("qla-launcher-" + label)).write_bytes((public_hex(key) + label).encode())
    prepare(source, out, "1.0.1", 2, public_hex(key), key)
    raw = (out / "manifest.json").read_bytes()
    key.public_key().verify((out / "manifest.json.sig").read_bytes(), raw)
    for arch in ("x86_64", "arm64"):
        item = json.loads(raw)["platforms"]["linux-" + arch]["launcher"]
        with tarfile.open(out / (item["asset"] + ".tar.gz")) as archive:
            assert archive.getnames() == ["qla-launcher"]
            assert archive.getmember("qla-launcher").mode == 0o755
            assert archive.extractfile("qla-launcher").read() == (source / item["asset"]).read_bytes()
    for arch, label in (("x86_64", "win64"), ("arm64", "win-arm64")):
        item = json.loads(raw)["platforms"]["windows-" + arch]["launcher"]
        with zipfile.ZipFile(out / ("qla-launcher-" + label + ".zip")) as archive:
            assert archive.namelist() == ["qla-launcher.exe"]
            assert archive.read("qla-launcher.exe") == (source / item["asset"]).read_bytes()
print("PASS Windows and Linux downloads")
