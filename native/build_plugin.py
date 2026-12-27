#!/usr/bin/env python3
"""Build the SpyAgentMP mod for GoldenEye 007 XBLA PC with zig cc.

    python native/build_plugin.py [--target windows|linux|all] [--package] [--install GAMEDIR] [--debug] [--zig PATH]
    python native/build_plugin.py --test

Writes native/build/mods/spyagentmp/ (the runtime's manifest, plugin/spyagentmp.dll|libspyagentmp.so, i18n/, assets/,
hooks.txt, the mod's updater, and Infinity's library with the licenses of what is in it) and, with --package, native/build/spyagentmp-mod-<VERSION>.zip, which extracts into
GoldenEye 007 XBLA PC's mods folder and is the asset the updater downloads. --install copies the mod folder into GAMEDIR/mods/.
--test builds and runs native/tests/test_plugin.c for this machine, and native/tests/online.py: players without the game
(native/tests/player.c) that meet on this mod's own server with a whole Infinity on this computer.

Two git submodules (git submodule update --init): infinity-sdk, the player's account, friends, server list, updater and bug
report; and npln/mod-core, the client of the seat server. Needs Zig 0.15 and Rust, and for the Linux library
cargo-zigbuild (cargo install cargo-zigbuild) and rustup target add x86_64-unknown-linux-gnu.
Lines marked RUNTIME: are where this file meets GoldenEye 007 XBLA PC's mod API; fit them to it.
"""
import argparse
import ipaddress
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
SRC = HERE / "src"
BUILD = HERE / "build"
PACKAGE = HERE / "package"
CORE_DIR = ROOT / "npln" / "mod-core"
if not (CORE_DIR / "modcore.py").exists():
    sys.exit("npln/mod-core is not here: git submodule update --init")
SDK = ROOT / "infinity-sdk"
if not (SDK / "parts" / "parts.py").exists():
    sys.exit("infinity-sdk is not here: git submodule update --init")
sys.dont_write_bytecode = True
sys.path[:0] = [str(CORE_DIR), str(SDK / "parts")]
import modcore  # noqa: E402
import parts  # noqa: E402

MOD_ID = "spyagentmp"
GAME_ID = "spyagentmp"          # at Infinity
# The App ID of the mod's app on Infinity's site: no secret. (The game's id alone does for infinity-dev, not for Infinity.)
APP_ID = "app_spyagentmp_9114f05477fc1bc8a6445008"
MOD_NAME = "SpyAgentMP"
MOD_REPO = "anarqz/SpyAgentMP"                # the updater's GitHub repo: its real name, not one that leads there
ENV = "SPYMP"
NAMES = parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV)
# (no default server: which one is the official one is Infinity's list's to say, and package() looks for any address)
PRODUCT = [*modcore.product_defines(id=MOD_ID, game=GAME_ID),
           *NAMES, f'-D{ENV}_APP_ID="{APP_ID}"']

# The mod's own sources (native/src). Add each new file here.
SOURCES = ["plugin.c", "page.c", "i18n.c", "net.c", "own.c", "syslink.c", "clean.c", "nx_json.c"]
# libjuice (third_party/libjuice, MPL-2.0): the ICE connections of System Link over the internet. Its own warnings
# are its own: built without -Werror and the mod's warning set.
JUICE = HERE / "third_party" / "libjuice"
JUICE_SOURCES = ["addr.c", "agent.c", "base64.c", "conn.c", "conn_mux.c", "conn_poll.c", "conn_thread.c", "const_time.c",
                 "crc32.c", "hash.c", "hmac.c", "ice.c", "juice.c", "log.c", "random.c", "stun.c", "tcp.c",
                 "timestamp.c", "turn.c", "udp.c"]
JUICE_FLAGS = ["-DJUICE_STATIC", "-DJUICE_EXPORTS", "-DNO_SERVER", "-DUSE_NETTLE=0", "-DRELEASE=1", "-std=c11", "-w"]
JUICE_LIBS = {"windows": ["-lbcrypt", "-liphlpapi"], "linux": []}
# Linux: glibc 2.31, so the library also loads on older distributions and container runtimes.
TARGETS = {"windows": ("x86_64-windows-gnu", f"{MOD_ID}.dll"), "linux": ("x86_64-linux-gnu.2.31", f"lib{MOD_ID}.so")}
WARN = ["-Wall", "-Wextra", "-Werror", "-std=c11"]
INCLUDE = ["-I", str(JUICE / "include"), "-DJUICE_STATIC", "-I", str(SRC), "-I", str(modcore.SRC),
           "-I", str(SDK / "include"), "-I", str(SDK / "parts" / "include"), "-I", str(SDK)]
# No folder of the computer that builds is in what players get (package() looks): a user's folder has their name.
HOME = pathlib.Path.home()
NO_FOLDERS = [f"-ffile-prefix-map={HOME}=~", f"-ffile-prefix-map={ROOT}={MOD_ID}"]
A_USERS_FOLDER = re.compile(rb"(?i)[a-z]:[\\/]{1,2}users[\\/]{1,2}[\w.~-]+[\\/]|/(?:home|users)/[\w.-]+/")
# Nor is a game server's address: Infinity's own two names are all there is of its network. (The compiler keeps the end of
# id.infinitymp.dev as a text of its own in Infinity's library, which also has 1.1.1.1.)
A_SERVER = re.compile(rb"(?i)([a-z0-9-]+(?:\.[a-z0-9-]+)*)\.(?:infinitymp|anarqz)\.dev|(?<![\d.])((?:\d{1,3}\.){3}\d{1,3})(?![\d.])")
NOT_GAME_SERVERS = {b"id", b"d", b"beholder"}
# What is taken of the mod core: the seat server's client, and the system layer under it
SEAT_CLIENT = {
    "windows": (["seatapi.c", "plat_win.c", "plat_http_win.c", "plat_secret_win.c"], ["-lws2_32", "-lwinhttp", "-lcrypt32"]),
    "linux": (["seatapi.c", "plat_posix.c", "plat_http_posix.c", "plat_secret_posix.c"], ["-lpthread", "-ldl"]),
}
# Infinity's library: Rust's target, and the file in the mod's folder. Not in plugin/: the runtime loads whatever is in
# there as a plugin.
LIBRARY = {
    "windows": ("x86_64-pc-windows-msvc", "infinity.dll"),
    "linux": ("x86_64-unknown-linux-gnu.2.31", "libinfinity.so"),
}


def version():
    return (ROOT / "VERSION").read_text().strip()


def core_sources(target):
    client, libs = SEAT_CLIENT[target]
    system = parts.SYSTEM[target]
    optional = [s for part in ("page", "update", "report") for s in parts.PARTS[part]]
    sources = [modcore.SRC / s for s in client] + [SDK / "parts" / s for s in [*optional, *system["sources"], *system["http"]]]
    return [str(s) for s in sources], list(dict.fromkeys(libs + system["link"]))


def cargo(cmd, cwd, zig):
    """In the crate's own folder (its .cargo/config.toml counts), into rust/target, which every build here shares."""
    cmd = ["cargo", *cmd, "--locked", "--target-dir", str(ROOT / "rust" / "target"), *(["-j", os.environ["SPYMP_JOBS"]] if os.environ.get("SPYMP_JOBS") else [])]
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=cwd, env=dict(os.environ, CARGO_ZIGBUILD_ZIG_PATH=str(zig)))


def build_library(zig, target):
    """Infinity's library from the SDK's source. Returns the file."""
    triple, name = LIBRARY[target]
    plain = triple.removesuffix(".2.31")
    # --config adds to the SDK's own flags; RUSTFLAGS would replace them
    flags = json.dumps([f"--remap-path-prefix={HOME}=~", f"--remap-path-prefix={ROOT}={MOD_ID}"])
    cargo(["zigbuild" if target == "linux" else "build", "--release", "-p", "infinity", "--target", triple,
           "--config", f"target.{plain}.rustflags={flags}"], SDK, zig)
    return ROOT / "rust" / "target" / plain / "release" / name


def library_licenses(out):
    """What Infinity's library is made of, with everybody's license texts: into one file beside it."""
    crates = {}
    for triple in ("x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"):
        said = subprocess.run(["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", triple],
                              check=True, cwd=SDK, stdout=subprocess.PIPE).stdout
        meta = json.loads(said)
        packages = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        todo = [i for i, p in packages.items() if p["name"] == "infinity"]
        while todo:
            i = todo.pop()
            if i in crates:
                continue
            crates[i] = packages[i]
            todo += [d["pkg"] for d in nodes[i]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
    lines, texts = [], {}
    for p in sorted(crates.values(), key=lambda p: (p["name"], p["version"])):
        folder = pathlib.Path(p["manifest_path"]).parent
        files = [f for f in sorted(folder.iterdir()) if f.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|unlicense)", f.name)]
        if not files and p["source"] is None or "git+" in (p["source"] or ""):   # one of a repository's: its license is at the top
            up = next((d for d in folder.parents if (d / "LICENSE").exists()), None)
            files = files or ([up / "LICENSE"] if up else [])
        named = f"{p['name']} {p['version']}"
        lines.append(f"{named}: {p['license'] or 'see its text'}" + (f", {p['repository']}" if p["repository"] else ""))
        for f in files:
            texts.setdefault(f.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip(), []).append(named)
    # and what the mod and its updater take of the SDK in C
    theirs = (SDK / "parts" / "src" / "qrcodegen.c").read_text(encoding="utf-8").replace("\r\n", "\n")
    notice = next(c for c in re.findall(r"/\*(.*?)\*/", theirs, re.S) if "Copyright" in c)
    notice = "\n".join(line.strip().removeprefix("*").strip() for line in notice.strip().splitlines())
    for named, text in (("Infinity SDK, parts", (SDK / "parts" / "LICENSE").read_text(encoding="utf-8").replace("\r\n", "\n").strip()),
                        ("QR Code generator library", notice)):
        texts.setdefault(text, []).append(named)
    said = ["The mod and its updater have parts of the Infinity SDK (MIT, https://github.com/InfinityMP/infinity-sdk) in them, with the "
            "QR Code generator library (MIT, https://www.nayuki.io/page/qr-code-generator-library).", "",
            "Infinity's library (infinity.dll, libinfinity.so) is built from these:", "", *lines]
    for text, of in texts.items():
        said += ["", "=" * 100, ", ".join(dict.fromkeys(of)), "=" * 100, "", text]
    out.write_text("\n".join(said) + "\n", encoding="utf-8", newline="\n")
    print(f"licenses: {len(crates)} crates, {len(texts)} texts", flush=True)


def mod_dir():
    return BUILD / "mods" / MOD_ID


def run(cmd):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


def build_juice(zig, triple, target, debug):
    """libjuice's objects for target, compiled apart (its own flags)."""
    out = BUILD / "obj" / target / "juice"
    out.mkdir(parents=True, exist_ok=True)
    objs = []
    extra = ["-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-D_CRT_SECURE_NO_WARNINGS"] if target == "windows" else ["-fPIC", "-D_GNU_SOURCE"]
    for s in JUICE_SOURCES:
        o = out / (s[:-2] + ".o")
        run([zig, "cc", "-target", triple, "-c", "-O0" if debug else "-O2", *JUICE_FLAGS, *extra, *NO_FOLDERS,
             "-I", JUICE / "include" / "juice", "-I", JUICE / "include", "-o", o, JUICE / "src" / s])
        objs.append(o)
    return objs


def build(zig, target, debug, out_dir, *more):
    """The plugin into out_dir. Returns the file."""
    triple, name = TARGETS[target]
    juice = build_juice(zig, triple, target, debug)
    out_dir.mkdir(parents=True, exist_ok=True)
    core, libs = core_sources(target)
    cmd = [zig, "cc", "-target", triple, "-shared", "-fvisibility=hidden", "-O0" if debug else "-O2", "-g" if debug else "-s",
           *WARN, *NO_FOLDERS, *INCLUDE, *PRODUCT, *more, f'-D{ENV}_VERSION="{version()}"', "-o", out_dir / name,
           *[SRC / s for s in SOURCES], *core, *juice]
    if target == "linux":
        cmd += ["-fPIC", "-D_GNU_SOURCE=", "-Wl,--no-undefined"]
    run(cmd + libs + JUICE_LIBS[target])
    for junk in list(out_dir.glob("*.lib")) + ([] if debug else list(out_dir.glob("*.pdb"))):
        junk.unlink()
    return out_dir / name


def build_updater(zig, target):
    triple, ext, extra = parts.UPDATER_TARGETS[target]
    out = mod_dir() / f"{MOD_ID}-updater{ext}"
    out.parent.mkdir(parents=True, exist_ok=True)
    run(parts.updater_command(zig, out, triple, extra, [*NAMES, *NO_FOLDERS]))
    for junk in mod_dir().glob("*.pdb"):
        junk.unlink()
    if target == "linux":
        (mod_dir() / f"{MOD_ID}-updater.sh").write_bytes((SDK / "parts" / "updater" / "updater.sh").read_bytes().replace(b"\r\n", b"\n"))


def write_manifest():
    # RUNTIME: the manifest GoldenEye 007 XBLA PC reads. Fit it to the runtime's format (mod.json, mod.toml, ...).
    # "id" is the updater's: it takes a package for another mod by it
    manifest = {"id": MOD_ID, "title": MOD_NAME, "version": version(), "has_plugin": True, "api": 1, "hooks": "hooks.txt"}
    (mod_dir() / "mod.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    hooks = HERE / "hooks.txt"
    if hooks.exists():
        shutil.copy2(hooks, mod_dir() / "hooks.txt")


def copy_package():
    for sub in ("i18n", "assets"):
        src = PACKAGE / sub
        if src.exists():
            shutil.copytree(src, mod_dir() / sub, dirs_exist_ok=True)
    shutil.copy2(ROOT / "CHANGELOG.md", mod_dir() / "CHANGELOG.md")


def users_folder(data):
    """A path in a user's folder that these bytes have, as text or as Windows' wide text; "" when there is none."""
    at = A_USERS_FOLDER.search(data) or A_USERS_FOLDER.search(data[::2]) or A_USERS_FOLDER.search(data[1::2])
    return at[0].decode("ascii", "replace") if at else ""


def game_server(data, library=False):
    """The address of a server that these bytes have, as text or as Windows' wide text; "" when there is none. library:
    they are Infinity's, where another text may stand right before the end of id.infinitymp.dev."""
    wide = b"\n".join(m[0][::2] for m in re.finditer(rb"(?:[ -~]\0){7,}", data))
    for m in [*A_SERVER.finditer(data), *A_SERVER.finditer(wide)]:
        if m[1] and m[1].lower() not in NOT_GAME_SERVERS and not (library and m[1].endswith(b"d") and m.string[:m.start()][-3:] != b"://"):
            return m[0].decode()
        if m[2] and m[2] != b"1.1.1.1":
            try:
                if ipaddress.ip_address(m[2].decode()).is_global:
                    return m[0].decode()
            except ValueError:   # a number too large: no address
                pass
    return ""


def package():
    """The zip, with the Unix modes that Linux needs. None when a file of it has a path in a user's folder, or a server's address."""
    for f in sorted(mod_dir().rglob("*")):
        if f.is_file() and (path := users_folder(f.read_bytes())):
            sys.exit(f"{f.relative_to(BUILD)} has a path in a user's folder, {path}: not packaged")
        if f.is_file() and (server := game_server(f.read_bytes(), f.name in [name for _, name in LIBRARY.values()])):
            sys.exit(f"{f.relative_to(BUILD)} has a server's address, {server}: not packaged")
    zpath = BUILD / f"{MOD_ID}-mod-{version()}.zip"
    runs = {f"{MOD_ID}-updater", f"{MOD_ID}-updater.sh"}
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(mod_dir().rglob("*")):
            if f.is_file():
                info = zipfile.ZipInfo.from_file(f, f.relative_to(BUILD / "mods").as_posix())
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = 3
                info.external_attr = (0o100000 | (0o755 if f.name in runs or f.suffix == ".so" else 0o644)) << 16
                z.writestr(info, f.read_bytes())
    print("packaged", zpath)
    return zpath


def test(zig):
    """The plugin's tests, for this machine: tests/test_plugin.c with the mod's sources, then tests/online.py."""
    for has, text in ((0, "https://id.infinitymp.dev https://beholder.anarqz.dev anarqz.dev 127.0.0.1 0.0.0.0 1.2.3"), (1, "x.infinitymp.dev"),
                      (1, "http://8.8.8.8:7002"), (1, "https://Play.id.anarqz.dev/")):
        for data in (text.encode(), b"\0\1" + text.encode("utf-16-le"), b"\1" + text.encode("utf-16-le")):
            assert bool(game_server(data)) == bool(has), (text, data)
    assert game_server(b"another textd.infinitymp.dev") and not game_server(b"another textd.infinitymp.dev", True)
    assert game_server(b"https://world.infinitymp.dev", True)
    target = "windows" if sys.platform == "win32" else "linux"
    exe = ".exe" if target == "windows" else ""
    core, libs = core_sources(target)
    out = BUILD / "tests" / f"test_plugin{exe}"
    out.parent.mkdir(parents=True, exist_ok=True)
    tests = [HERE / "tests" / "test_plugin.c"]
    mine = [SRC / s for s in SOURCES if s != "plugin.c"]   # plugin.c needs the runtime: tests fake what it calls
    juice = build_juice(zig, "native", target, False)
    cmd = [zig, "cc", *WARN, *INCLUDE, *PRODUCT, f"-D{ENV}_TESTING", f'-D{ENV}_VERSION="{version()}"', "-o", out, *tests, *mine, *core, *juice]
    if target == "linux":
        cmd += ["-D_GNU_SOURCE=", "-lpthread", "-ldl"]
    run(cmd + libs + JUICE_LIBS[target])
    # never the real Infinity, a browser, nor the accounts of whoever runs this
    away = {f"INFINITY_{n}": "http://127.0.0.1:9" for n in ("IDENTITY", "BEHOLDER", "RECORDS")}
    subprocess.run([str(out)], check=True, env=dict(os.environ, NPLN_NO_BROWSER="1", INFINITY_NO_BROWSER="1", INFINITY_ACCOUNTS_DIR=str(out.parent), **away))

    # The whole mod with the real library, on this mod's server and a whole Infinity on this computer
    player = BUILD / "tests" / f"player{exe}"
    plat, plat_libs = modcore.PLAT[target]
    run([zig, "cc", *WARN, *INCLUDE, *(["-D_GNU_SOURCE="] if target == "linux" else []), "-o", player, HERE / "tests" / "player.c",
         *[modcore.SRC / s for s in plat], *plat_libs, *(["-lws2_32"] if target == "windows" else [])])
    plugin = build(zig, target, False, BUILD / "tests" / "mod" / "plugin", f"-D{ENV}_TESTING")
    library = build_library(zig, target)
    cargo(["build", "-p", "infinity-dev"], SDK, zig)
    cargo(["build", "-p", "spyagentmp-server"], ROOT / "rust", zig)
    builds = ROOT / "rust" / "target" / "debug"
    sys.path.insert(0, str(HERE / "tests"))
    import online
    online.run(player, plugin, library, builds / f"server{exe}", builds / f"infinity-dev{exe}", CORE_DIR / "tests" / "fake_seat.py", SDK / "parts" / "tests")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", choices=["windows", "linux", "all"], default="all")
    ap.add_argument("--package", action="store_true")
    ap.add_argument("--install", metavar="GAMEDIR")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--zig")
    a = ap.parse_args()
    zig = modcore.zig_path(a.zig)
    if a.test:
        test(zig)
        return
    if mod_dir().exists():
        shutil.rmtree(mod_dir())
    for t in (["windows", "linux"] if a.target == "all" else [a.target]):
        build(zig, t, a.debug, mod_dir() / "plugin")
        build_updater(zig, t)
        shutil.copy2(build_library(zig, t), mod_dir() / LIBRARY[t][1])
    library_licenses(mod_dir() / "infinity-licenses.txt")
    write_manifest()
    copy_package()
    if a.package:
        package()
    if a.install:
        dest = pathlib.Path(a.install) / "mods" / MOD_ID
        shutil.copytree(mod_dir(), dest, dirs_exist_ok=True)
        print("installed", dest)


if __name__ == "__main__":
    main()
