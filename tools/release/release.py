#!/usr/bin/env python3
"""The release's files, in native/build/release/<version>/: spyagentmp-mod-<version>.zip, infinity.json and infinity-texts.json
(what the Infinity Launcher reads of the game and the mod: tools/release/launcher), and SHA256SUMS.

    python tools/release/release.py [--zig PATH] [--skip-tests]

SHA256SUMS's first line is "# spyagentmp <version>"; the mod's updater checks the zip against it.
.github/workflows/release.yml runs this for a tag.
"""
import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD = ROOT / "native" / "build"
LAUNCHER = ROOT / "tools" / "release" / "launcher"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig")
    ap.add_argument("--skip-tests", action="store_true")
    a = ap.parse_args()
    v = (ROOT / "VERSION").read_text().strip()
    # players sign in with the mod's app at Infinity
    build = (ROOT / "native" / "build_plugin.py").read_text(encoding="utf-8")
    if not re.search(r'^APP_ID = "app_spyagentmp_[0-9a-f]{20,}"$', build, re.M):
        sys.exit("native/build_plugin.py has no App ID of Infinity's site: nobody could sign in")
    # the Launcher and the mod's own updates look at the same repository
    theirs = json.loads((LAUNCHER / "infinity.json").read_text(encoding="utf-8"))["mod"]
    json.loads((LAUNCHER / "infinity-texts.json").read_text(encoding="utf-8"))
    if theirs["id"] != "spyagentmp" or f'MOD_REPO = "{theirs["repo"]}"' not in build:
        sys.exit("infinity.json and native/build_plugin.py name different repositories")
    zig = ["--zig", a.zig] if a.zig else []
    py = [sys.executable, "-X", "utf8", str(ROOT / "native" / "build_plugin.py")]
    if not a.skip_tests:
        subprocess.run(py + ["--test"] + zig, check=True)
    subprocess.run(py + ["--target", "all", "--package"] + zig, check=True)
    out = BUILD / "release" / v
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    sums = [f"# spyagentmp {v}"]
    for f in (BUILD / f"spyagentmp-mod-{v}.zip", LAUNCHER / "infinity.json", LAUNCHER / "infinity-texts.json"):
        shutil.copy2(f, out / f.name)
        sums.append(f"{hashlib.sha256((out / f.name).read_bytes()).hexdigest()}  {f.name}")
    (out / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8", newline="\n")
    print("release files in", out)


if __name__ == "__main__":
    main()
