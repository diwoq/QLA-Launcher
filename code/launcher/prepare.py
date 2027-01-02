"""Verify dependencies before extracting miniz and embedding launcher fonts."""
import hashlib
import json
import io
from pathlib import Path
import sys
import urllib.request
import zipfile
import tarfile

deps, out = map(Path, sys.argv[1:])
deps.mkdir(parents=True, exist_ok=True)
sources = {
    "stb_image.h": ("https://raw.githubusercontent.com/nothings/stb/f0569113c93ad095470c54bf34a17b36646bbbb5/stb_image.h",
        "594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3"),
    "bzip2.tar.gz": ("https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz",
        "ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269"),
    "json.hpp": ("https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp",
        "aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63"),
    "miniz.zip": ("https://codeload.github.com/richgel999/miniz/zip/refs/tags/3.0.2",
        "1b4fac7144a64d8d26c4642c25bd5b237599071eaf7c12fc6eaff294af31e931"),
    "OFL.txt": ("https://raw.githubusercontent.com/google/fonts/main/ofl/robotomono/OFL.txt",
        "50ab8dd54680d3473f649c9db86fece88434d097c7834475c1c72d2f8c429215"),
    "RobotoMono.ttf": ("https://raw.githubusercontent.com/google/fonts/main/ofl/robotomono/RobotoMono%5Bwght%5D.ttf",
        "66a80e79d17e4c7cabd162e2916578a4cc08fd19eef6e2a643305eae9c567b2b"),
    "stb_truetype.h": ("https://raw.githubusercontent.com/nothings/stb/master/stb_truetype.h",
        "428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f"),
}
for name, (url, digest) in sources.items():
    path = deps / name
    data = path.read_bytes() if path.exists() else urllib.request.urlopen(url, timeout=90).read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Hash mismatch for {name}")
    if not path.exists():
        path.write_bytes(data)
with tarfile.open(deps / "bzip2.tar.gz") as archive:
    bz = deps / "bzip2-1.0.8"
    bz.mkdir(exist_ok=True)
    for name in ("bzlib.c", "bzlib.h", "bzlib_private.h", "blocksort.c", "compress.c",
                 "crctable.c", "decompress.c", "huffman.c", "randtable.c", "LICENSE"):
        content = archive.extractfile(f"{bz.name}/{name}").read()
        if not (bz / name).exists() or (bz / name).read_bytes() != content:
            (bz / name).write_bytes(content)
with zipfile.ZipFile(deps / "miniz.zip") as archive:
    for name in archive.namelist():
        if name.endswith((".h", ".c")) and not (deps / name).exists():
            archive.extract(name, deps)
(out / "miniz_export.h").write_text("#define MINIZ_EXPORT\n")
fonts = Path(__file__).resolve().parents[2] / "content/pak01/fonts"
with (out / "font.h").open("w") as header:
    for name, var in [(Path(__file__).resolve().with_name("eclipse.png"), "eclipse"),
                      (Path(__file__).resolve().with_name("ql-icon.png"), "qlIcon"),
                      (Path(__file__).resolve().with_name("q3-icon.png"), "q3Icon"),
                      (Path(__file__).resolve().with_name("header-logo.png"), "headerLogo"),
                      (Path(__file__).resolve().with_name("qla-mark.png"), "qlaMark"),
                      ("RobotoMono.ttf", "fontData"), ("OFL.txt", "fontLicense"),
                      (fonts / "Outfit-SemiBold.ttf", "displayData"), (fonts / "Outfit-OFL.txt", "displayLicense")]:
        data = (deps / name).read_bytes() + b"\0"
        print(f"static const unsigned char {var}[] = {{", file=header)
        for i in range(0, len(data), 32):
            print(",".join(map(str, data[i:i+32])) + ",", file=header)
        print("};", file=header)

# Bundle starter settings and image digests only. JPEGs live in the disk cache.
catalog = Path(__file__).resolve().parents[2] / "config-center"
index = json.loads((catalog / "index.json").read_text(encoding="utf-8"))
profiles = {p["id"]: p for p in index["profiles"]}
index["profiles"] = [profiles[key] for key in ("classic", "diwoc", "mirage")]
with io.StringIO() as header:
    assets = ["index.json", "diwoc/brightitems.cfg"]
    for profile in index["profiles"]:
        assets.append(profile["id"] + "/player.cfg")
    for i, path in enumerate(assets):
        data = (json.dumps(index).encode() if path == "index.json" else (catalog / path).read_bytes())
        print(f"static const unsigned char asset{i}[] = {{", file=header)
        for start in range(0, len(data), 64):
            print(",".join(map(str, data[start:start+64])) + ",", file=header)
        print("};", file=header)
    print("static const std::map<string,std::string_view> bundled = {", file=header)
    for i, path in enumerate(assets):
        print(f'{{"{path}",{{(const char*)asset{i},sizeof(asset{i})}}}},', file=header)
    print("};", file=header)
    target = out / "config_assets.h"
    if not target.exists() or target.read_text() != header.getvalue():
        target.write_text(header.getvalue())
