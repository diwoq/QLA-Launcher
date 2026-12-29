"""Exercise the actual C++ updater inside a temporary game directory."""
from pathlib import Path
import json
import time
import platform
import subprocess
import sys
import tempfile
import zipfile
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from package import build, pack, read_archive

exe = Path(sys.argv[1]).resolve()
windows = sys.platform == "win32"
arch = "arm64" if platform.machine().lower() in ("arm64","aarch64") else "x86_64"
target = ("windows-" if windows else "linux-") + arch
suffix = ".exe" if windows else "." + arch
ext = ".dll" if windows else ".so"
client = "qla" + suffix
pak = "baseq3/pak01.pk3"
files = {name: name.encode() for name in [
    client, "qla-vulkan"+suffix, "baseq3/iobin.pk3", "SDL3.dll" if windows else "libSDL3.so.0",
    "opengl1"+arch+ext, "opengl2"+arch+ext, "vulkan"+arch+ext]}
files["baseq3/iobin.pk3"] = pack({"ui"+arch+ext: b"original"})
files[pak] = pack({"qla_default.cfg": b"original"})
if len(sys.argv)>2:
    files = read_archive(Path(sys.argv[2]))
key = Ed25519PrivateKey.generate()
with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    root = base/"game folder"
    feed = base/"feed"
    (root/"baseq3").mkdir(parents=True)
    original = root/"baseq3/pak00.pk3"
    original.write_bytes(b"untouched")
    manual = base/"existing client"
    (manual/"baseq3").mkdir(parents=True)
    (manual/"baseq3/pak00.pk3").write_bytes(b"untouched")
    (manual/client).write_bytes(b"existing client")
    binary_name="qla-launcher.exe" if windows else "qla-launcher"
    with zipfile.ZipFile(base/"test.zip","w") as archive:
        archive.write(exe,binary_name)
    with tempfile.TemporaryDirectory() as extraction:
        with zipfile.ZipFile(base/"test.zip") as archive:
            transient=Path(archive.extract(binary_name,extraction))
        transient.chmod(0o755)
        subprocess.run([transient, "--attach", manual],cwd=base,check=True)
    assert not transient.exists()
    assert (manual/"baseq3/pak00.pk3").read_bytes()==b"untouched"
    subprocess.run([manual/binary_name,"--attach",manual],cwd=base,check=True)
    assert (manual/client).read_bytes()==b"existing client"
    assert (manual/("qla-launcher.exe" if windows else "qla-launcher")).read_bytes()==exe.read_bytes()
    assert set(json.loads((manual/"launcher.json").read_text())["seenFeatures"]) >= {"launchMode", "restoreOnExit"}

    def release(serial, binary=exe):
        archive = base/"client.zip"
        archive.write_bytes(pack(files))
        build(str(serial), serial, [(target,archive,binary)],feed,key)
        (feed/"public.hex").write_text(key.public_key().public_bytes_raw().hex())

    def run(expected, binary=exe, mode=None):
        p = subprocess.run([binary, feed, root],capture_output=True, timeout=40)
        if expected is None:
            assert p.returncode==1, p
        else:
            assert not p.returncode and p.stdout.decode().split()==expected, p
            if mode is not None:
                assert p.stderr.decode().strip()==mode, p
        assert original.read_bytes()==b"untouched"

    assert not (manual/'.qla').exists()
    release(1)
    bare = base/"launcher only"
    (bare/"baseq3").mkdir(parents=True)
    bare_run = subprocess.run([exe, feed, bare],capture_output=True, timeout=40)
    assert not bare_run.returncode, bare_run
    assert "launcher" in bare_run.stdout.decode().split(), bare_run
    assert (bare/binary_name).is_file()
    missing = base/"missing baseq3"
    missing.mkdir()
    missing_run = subprocess.run([exe, feed, missing],capture_output=True, timeout=40)
    assert not missing_run.returncode, missing_run
    assert (missing/"baseq3").is_dir()
    partial = base/"partial"
    (partial/"baseq3").mkdir(parents=True)
    (partial/"baseq3/pak00.pk3").write_bytes(b"untouched")
    (partial/client).write_bytes(b"existing client")
    partial_run = subprocess.run([exe, feed, partial],capture_output=True, timeout=40)
    assert not partial_run.returncode, partial_run
    assert partial_run.stdout.decode().split()==["assets","dependencies","engine","launcher","renderers","vm"]
    assert partial_run.stderr.decode().strip()=="install", partial_run
    assert (partial/"baseq3/pak00.pk3").read_bytes()==b"untouched"
    run(["assets","dependencies","engine","launcher","renderers","vm"], mode="install")
    label = target.replace("x86_64", "x64")
    manual_files = read_archive(feed/("qla-"+label+(".zip" if windows else ".tar.gz")))
    assert binary_name not in manual_files and "launcher.json" not in manual_files
    assert all((root/name).read_bytes() == data for name, data in manual_files.items() if name in files and name not in ("COPYING.txt","README.txt") and not name.startswith("q3a/"))
    assert not (root/".qla").exists()
    run([])

    # Even correctly signed metadata must obey the local file and size policy.
    before = (root/"launcher.json").read_bytes()
    manifest = feed/"manifest.json"
    good = manifest.read_bytes()
    for change in ("oversize", "negative", "unexpected", "path"):
        data = json.loads(good)
        parts = data["platforms"][target]
        if change == "oversize":
            parts["engine"]["files"][client]["size"] = 2**32
        elif change == "negative":
            data["serial"] = -1
        elif change == "unexpected":
            parts["other"] = parts["assets"]
        else:
            members = parts["engine"]["files"]
            members["../other"] = members.pop(client)
        raw = json.dumps(data).encode()
        manifest.write_bytes(raw)
        (feed/"manifest.json.sig").write_bytes(key.sign(raw))
        run(None)
        assert (root/"launcher.json").read_bytes() == before
        assert not (base/"other").exists()
    release(1)
    run([])
    (root/"launcher.json").unlink()
    run([])
    (root/pak).write_bytes(b"older install")
    run(["assets"], mode="update")
    files[pak] = pack({"qla_default.cfg": b"changed"})
    prefs = root/"launcher.json"
    legacy = json.loads(prefs.read_text())
    assert set(legacy.pop("seenFeatures")) >= {"launchMode", "restoreOnExit"}
    prefs.write_text(json.dumps(dict(legacy, auto=True, vulkan=True)))
    subprocess.run([exe, "--server-history", root], check=True)
    release(2)
    run(["assets"])
    updated = json.loads(prefs.read_text())
    assert updated["auto"] and updated["vulkan"] and updated["serial"]==2
    assert set(updated["seenFeatures"]) == {"launchMode", "restoreOnExit"}
    assert updated["launchMode"]=="minimize" and not updated["restoreOnExit"]
    assert updated["serverLaunches"][-1]["address"] == "127.0.0.1:27960"
    for part, name in [("vm","baseq3/iobin.pk3"), ("dependencies","SDL3.dll" if windows else "libSDL3.so.0"),
                       ("renderers","vulkan"+arch+ext)]:
        files[name] = pack({"ui"+arch+ext: b"new"}) if part=="vm" else b"new"
        release(2)
        run([part])
        run([])
    (root/client).unlink()
    run(["engine"], mode="install")
    files[client] = b"changed"
    release(3)
    (feed/("engine-"+label+".zip")).write_bytes(b"corrupt")
    run(None)
    assert (root/client).read_bytes()!=b"changed"
    release(3)
    run(["engine"], mode="update")
    release(2)
    run(None)
    (feed/"manifest.json.sig").write_bytes(bytes(64))
    run(None)
    installed = root / ("qla-launcher.exe" if windows else "qla-launcher")
    update = base/"next"
    update.write_bytes(exe.read_bytes()+b"version 2")
    release(4, update)
    run(["launcher"], installed, mode="update")
    for _ in range(250):
        if (root/"resumed.json").exists() and not list(root.glob(".qla-stage-*")):
            break
        time.sleep(.02)
    assert json.loads((root/"resumed.json").read_text()) == ["--renderer","vulkan","+connect","test server"]
    assert not list(root.glob(".qla-stage-*"))
    assert installed.read_bytes()==update.read_bytes()
    run([], installed)
    before=(root/"launcher.json").read_bytes()
    files[pak]=pack({"qla_default.cfg": b"must roll back"})
    previous=(root/pak).read_bytes()
    update.write_bytes(b"invalid executable")
    release(5, update)
    run(None, installed)
    assert installed.read_bytes()==exe.read_bytes()+b"version 2"
    assert (root/"launcher.json").read_bytes()==before
    assert (root/pak).read_bytes()==previous
    update.write_bytes(exe.read_bytes()+b"no acknowledgement!")
    release(6, update)
    run(None, installed)
    assert installed.read_bytes()==exe.read_bytes()+b"version 2"
    assert (root/"launcher.json").read_bytes()==before
    assert (root/pak).read_bytes()==previous
    assert not list(root.glob(".qla-stage-*"))
    print("PASS: manifest bounds and allowlist, install, unchanged, adoption, assets, VM, dependencies, renderers, repair, corrupt ZIP, engine, downgrade, signature, self-update, restart, rollback")
