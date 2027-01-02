"""Prepare Config Center entries locally. No upload or git operations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from PIL import Image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CAT = ROOT / "config-center"
BUILD = ROOT / "build"
DRAFTS = BUILD / "config-drafts"
INDEX = CAT / "index.json"
WINDOWS = os.name == "nt"
TESTS = BUILD / "launcher" / ("Release/launcher-tests.exe" if WINDOWS else "launcher-tests")
GAME = ROOT.parent / "Quake-Live-Arena/build/config-preview-test/qla-vulkan.exe"
STEAM = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Steam/steamapps"
TRIX = "workshop/content/282440/543326437/baseq3/ui/lmiol"
TIMES = [48125, 52175, 75125, 32050, 39700]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def identifier(value):
    require(isinstance(value, str) and re.fullmatch(r"[a-z0-9_-]{1,32}", value)
            and not re.fullmatch(r"con|aux|nul|prn|com\d|lpt\d", value), f"Invalid ID {value!r}")
    return value


def shots():
    result = []
    demo = None
    for line in (HERE / "five.cfg").read_text().splitlines():
        if line.startswith("previewDemo "):
            demo = line.split('"')[1]
            require(re.fullmatch(r"[\w-]+", demo) and (HERE / "demos" / (demo + ".dm_91")).is_file(),
                    "Missing reference demo")
        else:
            match = re.fullmatch(r'previewShot (\d+) "([a-z0-9_]+)"', line)
            require(demo and match, "Invalid five.cfg")
            result.append((demo, match[2], int(match[1])))
    require(len(result) == len(TIMES), "Expected five shots")
    return result


def metadata(entry):
    identifier(entry["id"])
    for key, limit in (("name", 24), ("description", 200)):
        text = entry[key]
        require(isinstance(text, str) and text.strip() and text.isprintable()
                and len(text.encode()) <= limit, f"Invalid {key} (max {limit} UTF-8 bytes)")
    require(type(entry["revision"]) is int and 0 < entry["revision"] <= 2147483647,
            "Expected positive integer revision")


def validate(cfg, validator):
    require(0 < len(cfg) <= 65536 and b"\0" not in cfg and b"\x1a" not in cfg, "Invalid CFG size or bytes")
    subprocess.run([validator, "--validate-profile"], input=cfg, check=True)


def check_files(directory, validator):
    validate((directory / "player.cfg").read_bytes(), validator)
    hashes = {}
    for _, name, _ in shots():
        path = directory / (name + ".jpg")
        require(path.stat().st_size <= 2 * 1024**2, f"Oversized {path}")
        with Image.open(path) as image:
            require(image.format == "JPEG" and image.size == (1920, 1080), f"Invalid preview {path}")
            image.load()
        hashes[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    return hashes


def check(index, validator):
    scenes = [s[1] for s in shots()]
    require([row[0] for row in index["scenes"]] == scenes and index["cover"] == scenes[2],
            "Scene IDs or cover differ from reference")
    profiles = index["profiles"]
    require(len(profiles) <= 32, "Launcher supports up to 32 profiles")
    ids = set()
    for entry in profiles:
        metadata(entry)
        key = entry["id"]
        require(key not in ids, f"Duplicate ID {key}")
        ids.add(key)
        require(check_files(CAT / key, validator) == entry["images"], f"Image hashes differ for {key}")
    require({"classic", "diwoc", "mirage"} <= ids, "Missing offline profile")
    print(f"OK: {len(ids)} profiles, {len(ids)*5} previews")


def seed(index, game):
    """Prime previews for local testing before a PR reaches main."""
    root = game.resolve(strict=True)
    for entry in index["profiles"]:
        key = entry["id"]
        dest = root
        for component in ("config-center", "cache", key):
            dest = dest / component
            require(dest.resolve() == dest, f"Unexpected link at {dest}")
            dest.mkdir(exist_ok=True)
        for scene in entry["images"]:
            file = scene + ".jpg"
            with tempfile.NamedTemporaryFile(dir=dest, delete=False) as tmp:
                tmp.write((CAT / key / file).read_bytes())
            Path(tmp.name).replace(dest / file)
    print(f"Previews copied to {root / 'config-center/cache'}")


def clean(paths, validator):
    lines = []
    for path in paths:
        require(path.stat().st_size <= 1024**2, "Source file exceeds 1 MiB")
        for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
            if line.strip() and not line.lstrip().startswith("//"):
                lines.append(line.strip())
    raw = ("\n".join(lines) + "\n").encode()
    require(b"\x1a" not in raw and b"\0" not in raw, "Expected plain text CFG")
    result = subprocess.run([validator, "--filter-profile"], input=raw,
                            stdout=subprocess.PIPE, check=True).stdout.replace(b"\r\n", b"\n")
    validate(result, validator)
    print(f"Kept {len(result.splitlines())} of {len(lines)} settings and binds")
    return result


def capture(args, output):
    cfg = clean(args.files, args.validator)
    engine = args.engine.resolve(strict=True)
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        base = Path(tmp) / "baseqz"
        (base / "previews").mkdir(parents=True)
        shutil.copyfile(HERE / "five.cfg", base / "previews/five.cfg")
        shutil.copytree(HERE / "demos", base / "demos")
        if b'cg_brightItemsConfig "diwoc"' in cfg:
            (base / "brightitems").mkdir()
            shutil.copyfile(CAT / "diwoc/brightitems.cfg", base / "brightitems/diwoc.cfg")
        if b'cg_hudFiles "ui/lmiol/trix2_unbars.cfg"' in cfg:
            dest = base / "ui/lmiol"
            dest.mkdir(parents=True)
            for name in ("trix2_unbars.cfg", "scorebox.menu", "trix2.menu"):
                shutil.copyfile(args.steamapps / TRIX / name, dest / name)
        (base / "autoexec.cfg").write_bytes(cfg)
        command = [engine, "+set", "fs_homepath", tmp]
        for key, value in dict(fs_skipWorkshop=1, com_ignoreCrash=1, logfile=2, net_enabled=0,
                               s_initsound=0, cl_autoUpdate=0, r_fullscreen=0, r_windowedMode=23,
                               com_introplayed=1, com_maxfpsUnfocused=250, com_maxfpsMinimized=250,
                               cg_autoAction=0).items():
            command.extend(["+set", key, str(value)])
        command.extend("+wait 20 +set cg_drawFPS 0 +configPreview five quit".split())
        start = None
        if WINDOWS:
            start = subprocess.STARTUPINFO()
            start.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            start.wShowWindow = subprocess.SW_HIDE
        subprocess.run(command, cwd=engine.parent, timeout=150, check=True, startupinfo=start)
        log = (base / "qla-console.log").read_text(errors="replace")
        require("configPreview: complete (5/5)" in log, "Capture failed. Use QLA with configPreview support")
        stage = Path(tmp) / "draft"
        stage.mkdir()
        (stage / "player.cfg").write_bytes(cfg)
        for (demo, name, pos), server in zip(shots(), TIMES):
            marker = f"configPreview: {demo} {name} pos={pos} serverTime={server}"
            require(marker in log.splitlines(), f"Missing or mistimed frame {name}")
            with Image.open(base / "screenshots/config-preview" / (name + ".png")) as image:
                image.convert("RGB").save(stage / (name + ".jpg"), quality=92, subsampling=0)
        check_files(stage, args.validator)
        stage.rename(output)
    print(f"Review the filtered CFG and five images in {output}")


def add(args, index, draft):
    entry = dict(id=args.id, name=args.name, description=args.description, revision=1)
    metadata(entry)
    check(index, args.validator)
    entry["images"] = check_files(draft, args.validator)
    target = CAT / args.id
    require(len(index["profiles"]) < 32, "Catalog is full")
    require(not target.exists() and not target.is_symlink(), "Existing profile, refusing to overwrite")
    index["profiles"].append(entry)
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        stage = Path(tmp) / args.id
        stage.mkdir()
        for name in ["player.cfg"] + [s[1] + ".jpg" for s in shots()]:
            shutil.copyfile(draft / name, stage / name)
        new_index = Path(tmp) / "index.json"
        new_index.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        stage.rename(target)
        try:
            new_index.replace(INDEX)
        except OSError:
            target.rename(stage)
            raise
    print(f"Added {target} locally. Review index.json and the six new files before committing.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validator", type=Path, default=TESTS)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("check", help="Validate the entire source catalog")
    cache = commands.add_parser("seed", help="Copy checked previews to a local game cache")
    cache.add_argument("game", type=Path)
    draft = commands.add_parser("draft", help="Filter CFG files and render five shots in build/")
    draft.add_argument("id", type=identifier)
    draft.add_argument("files", nargs="+", type=Path)
    draft.add_argument("--engine", type=Path, default=GAME)
    draft.add_argument("--steamapps", type=Path, default=STEAM)
    publish = commands.add_parser("add", help="Add a reviewed draft locally without committing")
    publish.add_argument("id", type=identifier)
    publish.add_argument("--name", required=True)
    publish.add_argument("--description", required=True)
    args = parser.parse_args()
    args.validator = args.validator.resolve(strict=True)
    index = json.loads(INDEX.read_text(encoding="utf-8"))
    if args.action in ("check", "seed"):
        check(index, args.validator)
        if args.action == "seed":
            seed(index, args.game)
    elif args.action == "draft":
        DRAFTS.mkdir(parents=True, exist_ok=True)
        output = DRAFTS / args.id
        require(not output.exists() and not output.is_symlink(), "Draft already exists. Use a fresh ID")
        capture(args, output)
    else:
        add(args, index, DRAFTS / args.id)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        sys.exit(f"Config Center: {error}")
