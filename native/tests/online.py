"""Players of SpyAgentMP without the game, all on this computer: native/tests/player.c with the built plugin and Infinity's
real library, a whole Infinity (infinity-sdk's infinity-dev, ports 7461 to 7464), and this mod's own servers on 127.0.0.1.
The players are made up, and everything is in one temporary folder. No window, no browser.

Run by build_plugin.py --test, which builds the parts. SPYMP_TEST_OLD=<a released plugin>: a player of that version meets the
new one too.
"""
import http.cookiejar
import http.server
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

GAME = "spyagentmp"
# A name, as Infinity lists no server at an address like 127.0.0.1. It is the only one, with a port for each server: not every
# computer knows names under .localhost, so CI has this one in its hosts file, and run() looks for it.
NAME = "http://spyagentmp.localhost"
SEAT = NAME + ":7470"
OWN = "http://127.0.0.1:7480"   # a server with accounts of its own
GONE = NAME + ":2"              # nobody answers there
OLDER = NAME + ":3"             # nor there: the official server had this address, for a plugin built for tests
ANOTHER = NAME + ":4"           # nor there
IDENTITY = "http://127.0.0.1:7461"


def ask(url, body=None, bearer=None, method=None):
    """The status and the JSON of an answer; 0 when there is none."""
    headers = {"content-type": "application/json", **({"authorization": f"Bearer {bearer}"} if bearer else {})}
    q = urllib.request.Request(url, None if body is None else json.dumps(body).encode(), headers, method=method)
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=20) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        said = e.read()
        try:
            return e.code, json.loads(said or b"{}")
        except ValueError:
            return e.code, {}
    except (OSError, ValueError):
        return 0, {}


def sign_in_on_the_web(code, who):
    """What the player does in the browser: types the code, and is this one at infinity-dev's stand-in for Discord."""
    web = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
    at = web.open(f"{IDENTITY}/link?code={code}", timeout=20)
    state = urllib.parse.parse_qs(urllib.parse.urlsplit(at.url).query)["state"][0]
    page = web.open(f"{IDENTITY}/discord/callback?" + urllib.parse.urlencode({"code": who, "state": state}), timeout=20).read().decode()
    form = re.search(r"name=form value='([^']+)'", page)[1]
    ticks = [("agree", v) for v in re.findall(r"name=agree value=(\d+)", page)]
    web.open(f"{IDENTITY}/discord/confirm", urllib.parse.urlencode([("form", form), *ticks]).encode(), timeout=20).read()


def signed_in(server, name, pin, key=None):
    """The settings of 2.3.x after a sign-in with a server's own account: what is in use, and what is kept for the server."""
    if not key:
        key = 1469598103934665603
        for c in server.lower().encode():
            key = ((key ^ c) * 1099511628211) % 2**64
        key = f"{key:016x}"
    return {"pin_name": name, "pin": pin, "consent18": "1", "acct.list": key, f"acct.{key}.server": server, f"acct.{key}.name": name,
            f"acct.{key}.pin": pin, f"acct.{key}.consent": "1"}


class SlowNo(http.server.BaseHTTPRequestHandler):
    """A seat server that takes three seconds to refuse the first seat, and takes everybody after that."""
    seats = 0
    seat = {"sessionId": "s", "sessionKey": "k", "state": "seated", "ticket": {"token": "t"}, "nextPollMs": 10000}

    def answer(self, status, said):
        said = json.dumps(said).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)

    def do_GET(self):
        self.answer(200, SlowNo.seat if "/sessions/" in self.path else {"bootId": "b", "name": "slow", "lobbyEndpoint": "x:1", "seatsTotal": 1, "seated": 0, "queued": 0, "lobbies": {}})

    def do_DELETE(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.answer(200, {})

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if self.path == "/seat/v1/presence":
            return self.answer(200, {"token": "t", "name": "Rafa", "ttlMs": 90000, "privacyAccepted": True, "privacyVersion": "1"})
        if self.path != "/seat/v1/sessions":
            return self.answer(404, {"error": {"code": "NOT_FOUND", "message": "no"}})
        SlowNo.seats += 1
        if SlowNo.seats == 1:
            time.sleep(3)
            return self.answer(401, {"error": {"code": "PIN_WRONG", "message": "no"}})
        self.answer(201, SlowNo.seat)

    def log_message(self, *args):
        pass


class Lists(http.server.BaseHTTPRequestHandler):
    """The network's Beholder, with this server list."""
    servers = None   # the addresses in it; None: it can't be read
    official = ()    # which of them are official

    def do_GET(self):
        self.answer(None)

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("content-length") or 0)))

    do_PUT = do_POST
    do_DELETE = do_GET

    def answer(self, body):
        if self.path.split("?")[0].endswith("/listings"):
            status, said = 503, b"{}"
            if Lists.servers is not None:
                status, said = 200, json.dumps({"kind": "server", "items": [
                    {"id": f"S{n}", "name": f"Listed {n}", "region": "test", "version": "1", "players": 0, "capacity": 50, "endpoint": at,
                     "official": at in Lists.official, "meta": {}} for n, at in enumerate(Lists.servers)]}).encode()
        else:
            headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "content-length", "connection")}
            q = urllib.request.Request("http://127.0.0.1:7462" + self.path, body, headers, method=self.command)
            try:
                with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=40) as r:
                    status, said = r.status, r.read()
            except urllib.error.HTTPError as e:
                status, said = e.code, e.read()
        self.send_response(status)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)

    def log_message(self, *args):
        pass


class Counts(http.server.BaseHTTPRequestHandler):
    """A server that counts how often anybody asked it. `far`: one that takes a while to answer, else it has only errors."""

    def do_GET(self):
        self.server.asked += 1
        if self.server.far:
            time.sleep(0.4)
        said = b'{"bootId": "b", "name": "slow", "lobbyEndpoint": "x:1", "seatsTotal": 1, "seated": 0, "queued": 0, "lobbies": {}}' if self.server.far else b"{}"
        self.send_response(200 if self.server.far else 503)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)

    def log_message(self, *args):
        pass


def until(what, true, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if true():
            return
        time.sleep(0.1)
    raise RuntimeError(f"not in {seconds} s: {what}")


class Player:
    def __init__(self, name, cmd, env, folder):
        self.name, self.folder, self.lines = name, folder, []
        self.p = subprocess.Popen([str(c) for c in cmd], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                                  text=True, encoding="utf-8", errors="replace")
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.p.stdout:
            self.lines.append(line.rstrip("\n"))

    def tell(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def wait(self, pattern, since=0, seconds=60):
        """The first line that matches, after the first `since` ones."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for line in self.lines[since:]:
                if re.search(pattern, line):
                    return line
            if self.p.poll() is not None:
                break
            time.sleep(0.05)
        raise RuntimeError(f"{self.name}: no {pattern!r} after line {since}")

    def rows(self):
        n = len(self.lines)
        self.tell("rows")
        self.wait("^rows end", n)
        return [line[4:].split("|", 2) for line in self.lines[n:] if line.startswith("row ")]

    def shows(self, text, seconds=30):
        """Waits until a row of the page has the text; the rows then."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            rows = self.rows()
            assert len(rows) <= 13, f"{self.name}: {len(rows)} rows"
            if any(text in label or text in value for _, label, value in rows):
                return rows
            time.sleep(0.2)
        raise RuntimeError(f"{self.name}: the page never shows {text!r}, but {rows}")

    def says(self, text, seconds=30):
        """The same for a text that takes several rows."""
        until(f"{self.name}: {text}", lambda: text in " ".join(label for _, label, _ in self.rows()), seconds)

    def server(self):
        return re.search(r"^server=(.*)$", (self.folder / "settings.ini").read_text(encoding="utf-8"), re.M)[1]

    def kept(self, key):
        at = re.search(rf"^{re.escape(key)}=(.*)$", (self.folder / "settings.ini").read_text(encoding="utf-8"), re.M)
        return at[1] if at else ""

    def press(self, label):
        self.shows(label)
        n = len(self.lines)
        self.tell("press " + label)
        self.rows()
        assert not any("no such row" in line for line in self.lines[n:]), (self.name, label, self.lines[n:])

    def type(self, label, text):
        self.shows(label)
        self.tell(f"type {label}|{text}")
        self.rows()

    def end(self):
        self.tell("quit")
        took = int(re.search(r"\d+", self.wait("^ended ", 0, 40))[0])
        self.p.wait(10)
        assert took < 6000, f"{self.name}: the exit took {took} ms"


def match(host, guest, what):
    """One hosts, the other finds it in the list and joins; System Link's packets go both ways; both leave."""
    h, g = len(host.lines), len(guest.lines)
    host.tell("host")
    host.wait("^state 3 ", h)
    until(f"{guest.name} sees {host.name}'s match", lambda: any(host.name + " 1/4" in line for line in guest.lines[g:] if line.startswith("matches ")))
    guest.tell("join " + host.name)
    guest.wait("^state 3 ", g)
    host.wait("linked with " + guest.name, h)
    guest.tell("say who hosts?")
    host.wait(r"^got 10\.88\.0\.2 1000 1001 who hosts\?", h)
    host.tell("to 2 I do")
    guest.wait(r"^got 10\.88\.0\.1 1000 1000 I do", g)
    how = guest.wait("linked with " + host.name, g).split(")", 1)[1].split(" in ")[0].strip()
    print(f"  {what}: {guest.name} joined {host.name}'s match, packets both ways ({how})", flush=True)


def leave(*players):
    marks = [len(p.lines) for p in players]
    for p in players:
        p.tell("leave")
    for p, n in zip(players, marks):
        p.wait("^state 1 ", n)
    time.sleep(1)


def run(player_exe, plugin, library, server_exe, dev_exe, fake_seat, sdk_tests):
    """Raises when something isn't as it should be."""
    try:
        socket.gethostbyname(NAME[7:])
    except OSError:
        raise RuntimeError(f"this system doesn't know names under .localhost: add \"127.0.0.1 {NAME[7:]}\" to its hosts file") from None
    other = {n for f in pathlib.Path(__file__).parent.glob("*.*") for n in re.findall(r"[\w-]+\.localhost", f.read_text(encoding="utf-8"))} - {NAME[7:]}
    assert not other, f"some computers don't know {other}: another port of {NAME} does it"
    started, players = [], []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True, prefix="spymp-") as tmp:
        tmp = pathlib.Path(tmp)
        env = {k: v for k, v in os.environ.items() if not k.startswith(("SPYMP_", "INFINITY_"))}
        env.update(NO_PROXY="*", no_proxy="*", TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp), NPLN_NO_BROWSER="1", INFINITY_NO_BROWSER="1",
                   HOME=str(tmp), XDG_CONFIG_HOME=str(tmp / "config"), XDG_DATA_HOME=str(tmp / "share"), APPDATA=str(tmp / "appdata"))
        if sys.platform == "win32":   # a socket on every address would have the firewall ask whoever sits here
            env.update(SPYMP_SYSLINK_BIND="127.0.0.1", SPYMP_SYSLINK_RELAY="1")
        logs = tmp / "logs"
        logs.mkdir()
        mod = tmp / "game" / "mods" / "spyagentmp"
        (mod / "plugin").mkdir(parents=True)
        shutil.copy2(library, mod / library.name)

        def start(name, cmd, cwd=tmp, **more):
            log = open(logs / f"{name}.log", "ab")
            p = subprocess.Popen([str(c) for c in cmd], cwd=cwd, stdout=log, stderr=subprocess.STDOUT, env=env, **more)
            started.append(p)
            return p

        def answers(url, p):
            until(url, lambda: p.poll() is not None or ask(url)[0], 40)
            assert p.poll() is None, f"it ended before {url} answered"

        def stop(*ps):
            for p in ps:
                p.kill()
                p.wait()

        def new_server(data, port, *more):
            subprocess.run([str(server_exe), "host", "--public-ip", "127.0.0.1", "--name", "Test " + data.name, "--seat-bind", f"127.0.0.1:{port}",
                            "--data", str(data), "--init-only", *more], check=True, env=env, cwd=tmp, stdout=subprocess.DEVNULL)
            toml = (data / "server.toml").read_text(encoding="utf-8").replace('"0.0.0.0', '"127.0.0.1')
            assert "beholder_url" not in toml, "it would announce itself"
            (data / "test.toml").write_text(toml, encoding="utf-8")

        def play(name, server=SEAT, account=None, plugin=plugin, more=None, again=None, **settings):
            """account: whose Infinity accounts this player has; "new": nobody's. more: of the environment. again: the next start of
            this player."""
            folder = again.folder if again else tmp / f"player-{len(players)}-{name}"
            folder.mkdir(exist_ok=bool(again))
            if not again:
                (folder / "settings.ini").write_text("".join(f"{k}={v}\n" for k, v in {"server": server or "", **settings}.items()), encoding="utf-8")
            theirs = dict(env, INFINITY_IDENTITY=IDENTITY, INFINITY_BEHOLDER="http://127.0.0.1:7462", INFINITY_RECORDS="http://127.0.0.1:7464",
                          INFINITY_ACCOUNTS_DIR=str(tmp / "infinity-dev" / (account or name).lower()) if account != "new" else str(folder / "accounts"))
            theirs.update(more or {})
            if account == "new":
                (folder / "accounts").mkdir(exist_ok=True)
            p = Player(name, [player_exe, plugin, mod, folder], theirs, folder)
            started.append(p.p)
            players.append(p)
            return p

        def seated(server=SEAT):
            return ask(server + "/seat/v1/status")[1].get("seated")

        lists = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Lists)
        slow, count = (http.server.ThreadingHTTPServer(("127.0.0.1", 0), Counts) for _ in range(2))
        slow.far, count.far = True, False
        for one in (lists, slow, count):
            one.asked = 0
            threading.Thread(target=one.serve_forever, daemon=True).start()
        listed = {"INFINITY_BEHOLDER": f"http://127.0.0.1:{lists.server_address[1]}"}
        try:
            network = start("network", [dev_exe, "servers", GAME, "Ann", "Bob", "Cid", "Dan", "Moe", "Eve"], stdin=subprocess.PIPE)
            answers(IDENTITY + "/", network)

            def tell(line):
                network.stdin.write(line.encode() + b"\n")
                network.stdin.flush()

            tell("friends Ann Bob")
            data = tmp / "server"
            new_server(data, 7470, "--identity", IDENTITY, "--endpoint", SEAT)
            serve = [start("seat", [server_exe, "seat", "test.toml"], cwd=data), start("lobby", [server_exe, "lobby", "test.toml"], cwd=data)]
            answers(SEAT + "/seat/v1/status", serve[0])

            print("Infinity accounts, the server from the settings, as the Launcher writes it:")
            ann, bob = play("Ann"), play("Bob", "http://127.0.0.1:9", more=listed, identity=IDENTITY)   # Bob's server is gone
            for p in (ann, bob):
                p.wait("^name " + p.name)
            ann.wait("^state 1 ")
            print("  Bob's server is gone:", bob.wait("^state 0 (?!Connecting).")[8:])
            # Ann asks Bob over, who follows only to a server that Infinity lists
            ann.press("Friends")
            ann.press("Bob")
            ann.press("Invite to your server")
            ann.press("Back")
            bob.shows("Ann invites you")
            bob.press("Friends")
            bob.press("Ann")
            bob.press("Join")
            bob.says(f"The server list can't be read to check {SEAT}, so nothing changed.")
            Lists.servers = [ANOTHER]
            bob.press("Ann")
            bob.press("Join")
            bob.says(f"{SEAT} isn't in the server list, so nothing changed. If you trust it, type it under Server.")
            time.sleep(2)
            assert bob.server() == "http://127.0.0.1:9" and seated() == 1, "Bob followed to a server that isn't listed"
            Lists.servers.append(SEAT)
            time.sleep(10)   # for so long the list is not read again
            bob.press("Ann")
            bob.press("Join")
            bob.says("You play on Test server now.")
            bob.wait("^state 1 ")
            assert bob.server() == SEAT
            bob.press("Back")
            print("  Ann invited Bob, who joined Ann's server from the Friends page once Infinity listed it")
            match(ann, bob, "this version")
            # friends: Bob is there and online, and Ann can ask Bob over
            ann.press("Friends")
            ann.shows("Bob")
            ann.press("Bob")
            ann.shows("Remove")
            ann.press("Back")
            ann.press("Back")
            leave(bob, ann)
            assert seated() == 2
            # the server is started again: both are back by themselves, and a match works
            stop(*serve)
            ann.wait("syslink: seat poll failed", 0, 60)
            n = len(ann.lines), len(bob.lines)
            serve = [start("seat", [server_exe, "seat", "test.toml"], cwd=data), start("lobby", [server_exe, "lobby", "test.toml"], cwd=data)]
            answers(SEAT + "/seat/v1/status", serve[0])
            for p, k in zip((ann, bob), n):
                p.wait("is seated on", k, 150)
            time.sleep(1)
            match(bob, ann, "after a restart of the server")

            old = os.environ.get("SPYMP_TEST_OLD")
            if old:
                # its settings after a sign-in by PIN, as it writes them
                leave(ann, bob)
                dan = play("Dan", plugin=old, account="new", identity=IDENTITY, identity_name="test", pin_name="Dan", pin="246810", consent18="1")
                dan.wait("^state 1 ", 0, 90)
                match(ann, dan, "the released version joins")
                leave(dan, ann)
                match(dan, ann, "the released version hosts")
                leave(ann, dan)
                match(ann, bob, "and this version again")
                dan.end()

            # Bob signs out during the match: out of it, told so, and the seat is free
            k, had = len(bob.lines), seated()
            bob.press("Sign out")
            bob.shows("Sign out of Bob?")
            bob.press("Yes, sign out")
            line = bob.wait("^state 0 .*left the match", k)
            bob.wait("^name $", k)
            until("Bob's seat is free", lambda: seated() == had - 1)
            print("  signed out during the match:", line[8:])
            bob.end()
            # Ann is banned by Infinity's ... own server: the match and the seat end, and it isn't asked for in a row
            key = (data / "keys" / "lobby-tokens.txt").read_text(encoding="utf-8").split()[0]
            k = len(ann.lines)
            assert ask(SEAT + "/seat/v1/lobby/bans", {"bans": [{"name": "Ann", "reason": "test"}]}, key)[0] // 100 == 2
            line = ann.wait("^state 0 ", k, 90)
            time.sleep(6)
            tries = sum("seat join failed" in x for x in ann.lines[k:])
            assert tries <= 2, f"a refused seat was asked for {tries} times"
            print("  banned by the server:", line[8:], f"({tries} more tries in 6 s)")
            ann.end()
            until("every seat is given back", lambda: seated() == 0)

            tell("ban Cid")
            cid, new = play("Cid"), play("new", account="new")
            print("  banned by Infinity:", cid.wait("^state 0 (?!Connecting).", 0, 40)[8:])
            cid.shows("Signing out and in again may help.")
            print("  nobody signed in:", new.wait("^state 0 .*Sign in", 0, 40)[8:])
            new.press("Sign in")
            new.shows("Cancel")
            assert not any("127.0.0.1" in x and x.startswith("state") for x in new.lines)
            new.press("Cancel")
            new.press("Server")
            new.type("Address", "http://127.0.0.1:9")
            new.shows("No server answers there.", 40)
            new.type("Address", "not an address")
            new.shows("That isn't a server address.")
            new.press("Back")
            new.press("Updates")
            new.press("Back")
            new.press("Report a bug")
            new.press("Back")
            new.press("About")
            new.shows("Built on NobodyPlaysLonelyNow")
            new.press("Back")
            new.press("Sign in")
            until("the page shows the code", lambda: re.search(r"\b[A-Z0-9]{4}-[A-Z0-9]{4}\b", " ".join(a + " " + b for _, a, b in new.rows())))
            shown = " ".join(label + " " + value for _, label, value in new.rows())
            sign_in_on_the_web(re.search(r"\b([A-Z0-9]{4}-[A-Z0-9]{4})\b", shown)[1], "Nia")
            new.shows("Choose a gamertag")
            new.type("Gamertag", "Nia")
            new.press("Continue")
            new.wait("^name Nia")
            new.wait("^state 1 ")
            print("  signed in on the page with Discord's stand-in: Nia is seated")
            # started to play on a server that isn't listed (any more): stays where they were
            moe = play("Moe", more=dict(listed, INFINITY_PLAY=NAME + ":5"))
            moe.wait("^state 1 ")
            said = NAME + ":5 isn't in the server list, so nothing changed."
            moe.says(said)
            moe.press("Friends")
            moe.press("Back")
            moe.press("Server")
            moe.says(said)   # where it can be typed
            moe.press("Back")
            assert said not in " ".join(label for _, label, _ in moe.rows()), "the address never goes away"
            assert moe.server() == SEAT
            print("  started with a server that isn't listed: Moe is told, and plays on the one from before")
            for p in (cid, new, moe):
                p.end()

            print("which server, by Infinity's list alone:")
            Lists.servers = None
            eve = play("Eve", None, more=listed)
            print("  no server yet, and no list:", eve.wait("^state 3 .*list|^state 0 .*list", 0, 40)[8:])
            eve.press("Server")
            eve.shows("None yet")
            Lists.servers = [ANOTHER]
            print("  a list without an official one:", eve.wait("^state 0 There is no official server", 0, 40)[8:])
            far = f"{NAME}:{slow.server_port}"
            answers(far, network)
            slow.asked = 0
            Lists.servers += [far, NAME + ":9", SEAT]
            Lists.official = (far, NAME + ":9", SEAT)
            eve.wait("^state 1 ", 0, 90)
            assert slow.asked, "the far one wasn't measured"
            assert eve.server() == SEAT and eve.kept("official") == SEAT
            eve.end()
            print("  the nearest official one that answers is taken by itself")
            dark = dict(listed, INFINITY_BEHOLDER="http://127.0.0.1:9")
            eve = play("Eve", None, more=dark, official=SEAT)
            eve.wait("^state 1 ")
            eve.end()
            print("  a start without the list: the one from before")
            eve = play("Eve", GONE, more=listed)   # as a version before 2.4.2 left it
            eve.wait("^state 1 ", 0, 60)
            eve.says("Your server doesn't answer. You play on Test server for now.")
            assert eve.server() == GONE and not eve.kept("server_by"), "the player's server is given up"
            eve.press("Server")
            eve.press("Listed 3")   # the player wants to stay there
            until("the player's own choice", lambda: eve.server() == SEAT and eve.kept("server_by") == "list " + SEAT)
            eve.end()
            print("  a saved server that is gone from the list and doesn't answer: the official one stands in for it, until the player chooses it")
            eve = play("Eve", GONE, more=dict(listed, INFINITY_PLAY=OLDER))
            eve.says(f"{OLDER} isn't in the server list")
            eve.end()
            print("  a friend names an older address of the official server, and there are several official ones: not followed")
            before = Lists.servers, Lists.official
            Lists.servers, Lists.official = [ANOTHER, SEAT], (SEAT,)
            eve = play("Eve", GONE, more=dict(listed, INFINITY_PLAY=OLDER))
            eve.says("You play on Test server now.")
            eve.wait("^state 1 ")
            assert eve.server() == SEAT
            eve.end()
            eve = play("Eve", SEAT, more=dict(listed, INFINITY_PLAY=OLDER))
            eve.wait("^state 1 ")
            time.sleep(4)
            assert eve.server() == SEAT and not any("is not taken" in x or "is not followed" in x for x in eve.lines)
            eve.end()
            print("  the same with one official server: followed to where it is now, and nothing happens to who is there")
            eve = play("Eve", OLDER, more=listed)
            eve.wait("^state 1 ", 0, 60)
            eve.says("You play on Test server now.")
            assert eve.server() == SEAT
            eve.end()
            print("  the official server itself has another address now: saved")
            Lists.servers, Lists.official = before
            Lists.servers = [*Lists.servers, f"{NAME}:{count.server_port}"]
            answers(Lists.servers[-1], network)
            count.asked = 0
            for how, at, by in (("typed by the player", GONE, dict(server_by="typed " + GONE)), ("written by a launcher", GONE, dict(server_by="list " + SEAT)),
                                ("on the player's own network, and nobody noted who chose it", "http://127.0.0.1:9", {})):
                eve = play("Eve", at, more=listed, **by)
                eve.wait("no status", 0, 40)
                n = len(eve.lines)
                eve.wait("no status", n + 1, 40)
                time.sleep(3)
                assert eve.server() == at, how
                eve.end()
                print(f"  the same, {how}: it stays")
            assert not count.asked, "a community server was asked, and not by the page"
            Lists.servers, k = None, Lists.servers
            eve = play("Eve", GONE, more=dict(listed, INFINITY_PLAY=SEAT), server_by="typed " + GONE)
            eve.wait("the server list can't be read")
            time.sleep(3)
            assert not any("is not followed" in x for x in eve.lines), "refused while the list is on its way"
            Lists.servers = k
            eve.wait("^state 1 ")
            assert eve.server() == SEAT
            eve.end()
            print("  started with a server, and the list comes late: followed")

            print("a server with accounts of its own:")
            mine = tmp / "own"
            new_server(mine, 7480)
            serve += [start("own-seat", [server_exe, "seat", "test.toml"], cwd=mine), start("own-lobby", [server_exe, "lobby", "test.toml"], cwd=mine)]
            answers(OWN + "/seat/v1/status", serve[-2])
            st, made = ask(OWN + "/seat/v1/profiles", {"name": "Rafa"})
            assert st == 201, made
            wrong = "000000" if made["pin"] != "000000" else "111111"
            rafa = play("Rafa", OWN, "new", **signed_in(OWN, "Rafa", made["pin"]))
            rafa.wait("^state 1 ")
            luz = play("Luz", SEAT, "new")   # comes from the other server, and makes a gamertag here
            luz.wait("^state 0 .*Sign in", 0, 40)
            luz.press("Server")
            luz.type("Address", OWN)
            luz.shows("in use")
            until("Luz is on the other server", lambda: any("is chosen" in x for x in luz.lines))
            luz.press("Back")
            luz.type("Gamertag", "Luz")
            luz.press("Make a new gamertag")
            rows = luz.shows("Your PIN")
            pin = next(v for _, label, v in rows if label == "Your PIN")
            assert re.fullmatch(r"\d{6}", pin)
            assert any("Report a bug" in label for _, label, _ in rows), "the page is too long"
            luz.press("I am 18")
            luz.wait("^state 1 ")
            match(rafa, luz, "accounts of its own")
            kept = (luz.folder / "settings.ini").read_text(encoding="utf-8")
            assert f"pin={pin}\n" in kept and "pin_name=Luz\n" in kept, "2.3.x would not find the account"
            assert not any(pin in x for x in luz.lines if not x.startswith("row ")), "the PIN is in the log"
            if sys.platform != "win32":   # (there it would lie on the desktop of whoever runs this)
                (tmp / "Desktop").mkdir()
                played = tmp / "game" / "runtime" / "logs"
                played.mkdir(parents=True)
                version = re.search(r"SpyAgentMP (\S+) on GoldenEye", "\n".join(rafa.lines))[1]
                (played / "ge_001.log").write_text(f"a line of the game's\n[mod spyagentmp] SpyAgentMP {version} on GoldenEye 1.1.1\nand one with {made['pin']} in it\n"
                                                   "another mod's: 203.0.113.7:5000 and 2001:db8::7 at http://play.example.net:7000/x\n", encoding="utf-8")
                (played / "ge_002.log").write_text("[mod spyagentmp] SpyAgentMP 2.3.0 on GoldenEye 1.1.1\nlinked: 203.0.113.8 an old line\n", encoding="utf-8")
                rafa.press("Report a bug")
                rafa.press("Make the report")
                rafa.shows("Open the form")
                made_zip = next(tmp.rglob("*.zip"))
                with zipfile.ZipFile(made_zip) as z:
                    inside = {n: z.read(n).decode("utf-8", "replace") for n in z.namelist()}
                assert any("a line of the game's" in x for x in inside.values()), list(inside)
                assert not any(made["pin"] in x for x in inside.values()), "the PIN is in the report"
                assert "logs/ge_001.log" in inside and "logs/ge_002.log" not in inside, list(inside)
                assert "another mod's: <address>:5000 and <address> at http://<address>/x" in inside["logs/ge_001.log"]
                for there in ("203.0.113", "2001:db8", "example.net", "127.0.0.1", "an old line"):
                    assert not any(there in x for x in inside.values()), f"{there} is in the report"
                assert not list(rafa.folder.glob("bug-*")), "the copies are still there"
                print(f"  a bug report: {sorted(inside)} in {made_zip.parent.name}, without the PIN and addresses")
            for p in (luz, rafa):
                p.end()
            until("every seat is given back", lambda: seated(OWN) == 0)
            # the official server has accounts of its own, kept under the key of its first address: found under its new name,
            # and nobody else gets that PIN
            old, new_name = "b707203be6a38717", OWN.replace("http://127.0.0.1", NAME)
            Lists.servers, Lists.official = [new_name], ()
            rafa = play("Rafa", new_name, "new", more=listed, **signed_in(GONE, "Rafa", made["pin"], old))
            rafa.wait("^state 0 .*Sign in", 0, 40)
            assert not any("is seated" in x or "seat join" in x for x in rafa.lines), "a PIN went to a server that isn't official"
            rafa.end()
            Lists.official = (new_name,)
            rafa = play("Rafa", GONE, "new", more=listed, **signed_in(GONE, "Rafa", made["pin"], old))
            rafa.wait("Rafa is seated on the official server", 0, 60)
            rafa.says("Your server doesn't answer. You play on Test own for now.")
            assert rafa.server() == GONE and rafa.kept(f"acct.{old}.pin") == made["pin"] == rafa.kept("pin")
            rafa.end()
            rafa = play("Rafa", OLDER, "new", more=listed, **signed_in(OLDER, "Rafa", made["pin"], old))
            rafa.wait("Rafa is seated on the official server", 0, 60)
            assert rafa.server() == new_name and rafa.kept(f"acct.{old}.pin") == made["pin"] == rafa.kept("pin")
            assert not any(made["pin"] in x for x in rafa.lines if not x.startswith("row ")), "the PIN is in the log"
            rafa.end()
            print("  the official server has another name: its gamertag and PIN are found")
            # a community server that is started again, for longer than the list keeps it
            home = new_name
            Lists.servers, Lists.official = [home, SEAT], (SEAT,)
            moe = play("Moe", home, more=listed, server_by="list " + home, **signed_in(home, "Rafa", made["pin"]))
            moe.wait("Rafa is seated on a community server")
            moe.end()
            stop(*serve[-2:])
            Lists.servers = [SEAT]
            left = (moe.folder / "settings.ini").read_text(encoding="utf-8").splitlines()
            moe = play("Moe", again=moe, more=listed)
            moe.wait("Moe is seated on the official server", 0, 60)
            moe.says("Your server doesn't answer. You play on Test server for now.")
            moe.end()
            now = (moe.folder / "settings.ini").read_text(encoding="utf-8").splitlines()
            assert [x for x in left if x not in now] == [] and moe.server() == home, (left, now)
            assert not any(made["pin"] in x for x in moe.lines), "the PIN is in the log"
            serve[-2:] = [start("own-seat", [server_exe, "seat", "test.toml"], cwd=mine), start("own-lobby", [server_exe, "lobby", "test.toml"], cwd=mine)]
            answers(OWN + "/seat/v1/status", serve[-2])
            Lists.servers = [home, SEAT]
            moe = play("Moe", again=moe, more=listed)
            moe.wait("Rafa is seated on a community server", 0, 60)
            assert not any("Moe is seated" in x for x in moe.lines) and moe.server() == home
            moe.end()
            print("  a community server is away during one start: the official one stands in, and the next start is on it again, with its account")
            # an account in the settings that never signed in: whose PIN it is can't be known, so the player is asked
            uma = play("Uma", OWN, "new", pin_name="Rafa", pin=made["pin"], consent18="1")
            uma.wait("^state 0 .*Sign in", 0, 40)
            uma.shows("Your gamertag on this server")
            assert not any("seat join" in x or "is seated" in x for x in uma.lines), "a PIN went to a server by itself"
            uma.type("Gamertag", "Rafa")
            uma.type("PIN", made["pin"])
            uma.press("Sign in")
            uma.press("I am 18")
            uma.wait("is seated on")
            uma.end()
            print("  written by hand: asked for once more, then seated")
            eva = play("Eva", OWN, "new", **signed_in(OWN, "Rafa", wrong))
            print("  a wrong PIN:", eva.wait("^state 0 (?!Connecting).", 0, 40)[8:])
            time.sleep(6)
            assert sum("seat join failed" in x for x in eva.lines) == 1, "a wrong PIN was sent again"
            eva.end()
            # signed out and in again, with the same name and PIN, while the server still thinks of its first refusal
            slow = http.server.ThreadingHTTPServer(("127.0.0.1", 0), SlowNo)
            threading.Thread(target=slow.serve_forever, daemon=True).start()
            at = f"http://127.0.0.1:{slow.server_address[1]}"
            ivo = play("Ivo", at, "new", **signed_in(at, "Rafa", "222222"))
            until("the first seat is asked for", lambda: SlowNo.seats == 1)
            ivo.press("Sign out")
            ivo.press("Yes, sign out")
            ivo.type("Gamertag", "Rafa")
            ivo.type("PIN", "222222")
            ivo.press("Sign in")
            ivo.wait("own account: Rafa on")
            assert not any("seat join failed" in x for x in ivo.lines), "too late for this test"
            ivo.wait("seat join failed")
            ivo.wait("is seated on", 0, 15)
            ivo.end()
            slow.shutdown()
            print("  refused, but signed in again meanwhile with the same PIN: seated")

            # a server whose policy changed since the player accepted it
            port = tmp / "port"
            fake = start("fake", [sys.executable, "-I", fake_seat, port])
            until("the fake server's port", lambda: port.exists() and port.read_text().strip())
            at = "http://127.0.0.1:" + port.read_text().strip()
            answers(at + "/seat/v1/status", fake)
            assert ask(at + "/test/v1/config", {"enforce": True})[0] == 204
            gil = play("Gil", at, "new", **signed_in(at, "Rafa", "222222"))
            print("  another policy than the one that was accepted:", gil.wait("^state 0 Accept", 0, 60)[8:])
            gil.press("I am 18")
            gil.wait("is seated on")   # (it has no matches, and says that)
            gil.wait("^state 0 The server's matches don't answer")
            assert ask(at + "/test/v1/state")[1]["accepted"] == ["Rafa"]
            gil.end()

            for p in players:
                for line in p.lines if p.name != "Dan" else ():   # (2.3.0 did tell the address)
                    assert not re.match(r"state .*(://|localhost|127\.0)", line), (p.name, line)
                    # nor does its log name a computer: not a player's, not a server's
                    assert not re.match(r"log .*(localhost|127\.0|10\.99\.|10\.88\.|typ )", line), (p.name, line)
        except BaseException:
            for f in sorted(logs.glob("*.log")):
                print(f"---- {f.name}\n{f.read_text(encoding='utf-8', errors='replace')[-2500:]}")
            for p in players:
                print(f"---- {p.name}\n" + "\n".join(p.lines[-60:]))
            raise
        finally:
            for one in (lists, slow, count):
                one.shutdown()
                one.server_close()
            for p in reversed(started):
                if p.poll() is None:
                    p.kill()
                p.wait()
    print("spyagentmp online tests: ok")