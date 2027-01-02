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
from package import build, digest, pack, read_archive

exe = Path(sys.argv[1]).resolve()
windows = sys.platform == "win32"
arch = "arm64" if platform.machine().lower() in ("arm64","aarch64") else "x86_64"
target = ("windows-" if windows else "linux-") + arch
suffix = ".exe" if windows else "." + arch
ext = ".dll" if windows else ".so"
client = "qla" + suffix
pak = "baseqz/qla/pak01.pk3"
files = {name: name.encode() for name in [
    client, "qla-vulkan"+suffix, "baseqz/qla/iobin.pk3", "SDL3.dll" if windows else "libSDL3.so.0",
    "qla-opengl1"+arch+ext, "qla-opengl2"+arch+ext, "qla-vulkan"+arch+ext]}
files["baseqz/qla/iobin.pk3"] = pack({"ui"+arch+ext: b"original"})
files[pak] = pack({"qla_default.cfg": b"original"})
if len(sys.argv)>2:
    files = read_archive(Path(sys.argv[2]))
key = Ed25519PrivateKey.generate()
with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    root = base/"game folder"
    feed = base/"feed"
    (root/"baseqz").mkdir(parents=True)
    original = root/"baseqz/pak00.pk3"
    original.write_bytes(b"untouched")
    neighbors = ["baseqz/pak01.pk3", "baseqz/qzbin.pk3", "baseqz/qzconfig.cfg",
                 "baseqz/repconfig.cfg", "baseqz/iobin.pk3",
                 *[r+arch+ext for r in ("opengl1", "opengl2", "vulkan")]]
    for name in neighbors:
        (root/name).write_bytes(b"preserve")
    manual = base/"existing client"
    (manual/"baseqz").mkdir(parents=True)
    (manual/"baseqz/pak00.pk3").write_bytes(b"untouched")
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
    assert (manual/"baseqz/pak00.pk3").read_bytes()==b"untouched"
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
        assert not (root/"baseq3").exists()
        assert all((root/name).read_bytes()==b"preserve" for name in neighbors)

    assert not (manual/'.qla').exists()
    release(1)
    # Older standalone releases work on baseq3 but must never replace QZ renderers.
    old = json.loads((feed/"manifest.json").read_bytes())
    parts = old["platforms"][target]
    for part in ("assets", "vm"):
        name, info = next(iter(parts[part]["files"].items()))
        parts[part]["files"] = {name.replace("baseqz/qla/", "baseq3/"): info}
    renderers = parts["renderers"]
    legacy_files = {name[4:]: files[name] for name in renderers["files"]}
    data = pack(legacy_files)
    (feed/renderers["asset"]).write_bytes(data)
    renderers.update(digest(data), files={name: digest(b) for name,b in legacy_files.items()})
    raw = json.dumps(old).encode()
    (feed/"manifest.json").write_bytes(raw)
    (feed/"manifest.json.sig").write_bytes(key.sign(raw))
    run(None)
    legacy_dir = base/"legacy install"
    (legacy_dir/"baseq3").mkdir(parents=True)
    subprocess.run([exe, feed, legacy_dir], check=True, capture_output=True, timeout=40)
    assert (legacy_dir/"baseq3/iobin.pk3").is_file() and not (legacy_dir/"baseqz").exists()
    release(1)
    subprocess.run([exe, feed, legacy_dir], check=True, capture_output=True, timeout=40)
    assert (legacy_dir/pak).is_file() and (legacy_dir/"baseqz/qla/iobin.pk3").is_file()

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
    assert (missing/"baseqz/qla").is_dir()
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
    subprocess.run([exe, "--config-center", base/"config-center-test"], check=True)
    release(2)
    run(["assets"])
    updated = json.loads(prefs.read_text())
    assert updated["auto"] and updated["vulkan"] and updated["serial"]==2
    assert set(updated["seenFeatures"]) == {"launchMode", "restoreOnExit"}
    assert updated["launchMode"]=="minimize" and not updated["restoreOnExit"]
    assert updated["serverLaunches"][-1]["address"] == "127.0.0.1:27960"
    for part, name in [("vm","baseqz/qla/iobin.pk3"), ("dependencies","SDL3.dll" if windows else "libSDL3.so.0"),
                       ("renderers","qla-vulkan"+arch+ext)]:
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
    # Production publishes the game and launcher in separate signed manifests.
    game = json.loads(manifest.read_bytes())
    image = game["platforms"][target].pop("launcher")
    raw = json.dumps(game).encode()
    manifest.write_bytes(raw)
    (feed/"manifest.json.sig").write_bytes(key.sign(raw))
    run([], installed)
    standalone = dict(schema=2, product="QLA-Launcher", serial=1000000,
                      version="2.0.0", platforms={target: {"launcher": image}})
    raw = json.dumps(standalone).encode()
    (feed/"standalone.json").write_bytes(raw)
    (feed/"standalone.sig").write_bytes(key.sign(raw))
    run(["launcher"], installed, mode="update")
    for _ in range(250):
        if (root/"resumed.json").exists() and not list(root.glob(".qla-stage-*")):
            break
        time.sleep(.02)
    assert json.loads((root/"resumed.json").read_text()) == ["--renderer","vulkan","+connect","test server"]
    assert not list(root.glob(".qla-stage-*"))
    assert installed.read_bytes()==update.read_bytes()
    run([], installed)
    assert json.loads(prefs.read_text())["version"] == game["version"]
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
