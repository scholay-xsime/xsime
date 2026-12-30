#!/usr/bin/env python3
"""rimes-account and those who ask it, with a real keyring and a stand-in for the service."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import queue
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from urllib.parse import parse_qs, urlsplit
import urllib.error
import urllib.request

sys.path.insert(0, str(Path(__file__).parent))
from stand_in_site import END, PASSWORD, Site, delta, sse  # noqa: E402

HELPER, PROBE = (Path(path).resolve() for path in sys.argv[1:3])
del sys.argv[1:3]
PRACTICE = os.environ.pop("XSIME_E2E_URL", None)  # its address: Shared/ServiceCore/README.md, Tests
BUILT_IN = "58494d450a1a4b1d8e00000000000001"
OWN = "a" * 32
API = "openai-compatible"
WRITERS = ("builtin.polisher", "builtin.latex", "builtin.scholay")
BUS = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy>
</busconfig>"""


class Probe:
    """One of XSIME's programs. What it says comes line by line."""

    def __init__(self, env, *words):
        self.process = subprocess.Popen([PROBE, *words], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for line in self.process.stdout:
            self.lines.put(json.loads(line))
        self.lines.put(None)

    def next(self, wanted=lambda line: True, patience=20):
        end = time.monotonic() + patience
        last = None
        while True:
            try:
                line = self.lines.get(timeout=max(0.01, end - time.monotonic()))
            except queue.Empty:
                raise AssertionError(f"waited in vain; last: {last}") from None
            if line is None:
                raise AssertionError(f"it ended; last: {last}")
            if wanted(line):
                return line
            last = line

    def rest(self):
        self.reader.join(30)
        lines = []
        while (line := self.lines.get(timeout=1)) is not None:
            lines.append(line)
        self.process.stdin.close()
        self.process.stdout.close()
        self.process.wait(10)
        return lines

    def stop(self):
        self.process.stdin.close()
        self.process.wait(10)


class AccountTest(unittest.TestCase):
    has_keyring = True

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="xsime-account-"))
        self.addCleanup(shutil.rmtree, self.root, True)
        self.site = Site()
        self.addCleanup(self.site.server.server_close)
        for name in ("run", "home", "data"):
            (self.root / name).mkdir(mode=0o700)
        self.env = {name: value for name, value in os.environ.items() if not name.lower().endswith("_proxy") and name not in ("DISPLAY", "WAYLAND_DISPLAY")}
        self.env.update(HOME=str(self.root / "home"), XDG_DATA_HOME=str(self.root / "home/.local/share"), XDG_RUNTIME_DIR=str(self.root / "run"),
                        RIMES_USER_DIR=str(self.root / "data"), RIMES_ACCOUNT=str(HELPER), RIMES_ACCOUNT_ADDRESS=self.site.address)
        config = self.root / "bus.conf"
        config.write_text(BUS)
        bus = subprocess.Popen(["dbus-daemon", "--nofork", f"--config-file={config}", "--print-address=1"], env=self.env, stdout=subprocess.PIPE, text=True)
        self.addCleanup(bus.wait)
        self.addCleanup(bus.stdout.close)
        self.addCleanup(bus.kill)
        self.bus = bus
        self.env["DBUS_SESSION_BUS_ADDRESS"] = bus.stdout.readline().strip()
        if self.has_keyring:
            self.keyring = self.unlock()
        self.addCleanup(self.end_helper)

    def unlock(self):
        keyring = subprocess.Popen(["gnome-keyring-daemon", "--foreground", "--unlock", "--components=secrets"], env=self.env,
                                   stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        keyring.stdin.write(b"keyring-of-the-test")
        keyring.stdin.close()
        self.addCleanup(keyring.wait)
        self.addCleanup(keyring.kill)
        self.until(lambda: self.gdbus("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus.GetNameOwner", "org.freedesktop.secrets").returncode == 0)
        return keyring

    def gdbus(self, name, path, method, *arguments):
        return subprocess.run(["gdbus", "call", "--session", "-d", name, "-o", path, "-m", method, *arguments], env=self.env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=20)

    def lock(self):
        done = self.gdbus("org.freedesktop.secrets", "/org/freedesktop/secrets", "org.freedesktop.Secret.Service.Lock",
                          "[objectpath '/org/freedesktop/secrets/aliases/default']")
        self.assertEqual(done.returncode, 0, done.stdout)

    def until(self, done, patience=15):
        end = time.monotonic() + patience
        while not (value := done()):
            self.assertLess(time.monotonic(), end, "waited in vain")
            time.sleep(0.03)
        return value

    def helpers(self):
        """The processes of this test's rimes-account."""
        found = []
        for process in Path("/proc").iterdir():
            with contextlib.suppress(OSError, ValueError):
                environment = (process / "environ").read_bytes().split(b"\0")
                if process.name.isdigit() and (process / "comm").read_text().strip() == "rimes-account" and f"RIMES_USER_DIR={self.env['RIMES_USER_DIR']}".encode() in environment \
                        and (process / "stat").read_text().rsplit(")", 1)[1].split()[0] != "Z":
                    found.append(int(process.name))
        return found

    def end_helper(self):
        for process in self.helpers():
            with contextlib.suppress(ProcessLookupError):
                os.kill(process, signal.SIGKILL)

    def probe(self, *words, **env):
        probe = Probe({**self.env, **env}, *words)
        self.addCleanup(probe.process.stdout.close)
        self.addCleanup(probe.process.stdin.close)
        self.addCleanup(probe.process.wait)
        self.addCleanup(probe.process.kill)
        return probe

    def call(self, name, /, **arguments):
        return self.probe("call", name, json.dumps(arguments)).rest()[-1]

    def result(self, name, /, **arguments):
        reply = self.call(name, **arguments)
        self.assertTrue(reply["ok"], reply)
        return reply["result"]

    def settings(self):
        return self.probe("settings").rest()[0]

    def providers(self):
        return [provider["id"] for provider in self.settings()["providers"]]

    def sign_in(self):
        browser = self.probe("call", "signIn")
        page = browser.next(lambda line: "open" in line)["open"]
        self.assertTrue(self.result("answer", address=self.site.agree(page)))
        self.assertEqual(browser.rest()[-1]["result"], True)

    def state(self):
        return self.result("state")

    def asks(self, plugin):
        """The connector of a plug-in and the Provider."""
        return tuple(self.probe("asks", plugin).rest()[0])

    def place(self):
        """The folder of the socket."""
        fixed = Path(f"/run/user/{os.getuid()}")
        [found] = [socket.parent for folder in (self.root, *([fixed] if fixed.is_dir() else [])) for socket in folder.rglob("socket")
                   if socket.is_socket() and (folder == self.root or socket.parent.name.endswith(hashlib.sha256(self.env["RIMES_USER_DIR"].encode()).hexdigest()[:16]))]
        return found

    def ask(self, *pieces, status=200, body=None, words=("plain", "你好")):
        self.site.answers = [(status, body if body is not None else list(pieces))]
        return self.probe(*words).rest()


class SignedOut(AccountTest):
    def test_nothing_is_asked_of_the_network(self):
        watch = self.probe("watch")
        first = watch.next()
        self.assertIn("登录", first["words"]["signedOutNote"])
        self.result("showAccount")
        state = watch.next(lambda line: line["state"]["loaded"])["state"]
        self.assertEqual((state["phase"], state["error"]), ("signedOut", None))
        self.assertEqual(self.site.paths, [])
        self.assertEqual(self.providers(), [])
        watch.stop()

    def test_an_answer_nobody_waits_for(self):
        self.assertEqual(self.probe("answer", "xsime://sign-in?code=x&state=y").rest(), [False])
        self.assertEqual(self.helpers(), [])  # nobody can wait where nothing runs
        self.assertFalse(self.result("answer", address="xsime://sign-in?code=x&state=y"))
        self.assertEqual(self.site.paths, [])

    def test_no_browser(self):
        browser = self.probe("call", "signIn", PROBE_NO_BROWSER="1")
        self.assertEqual(browser.rest()[-1]["result"], False)
        self.assertEqual(self.state()["error"]["message"], "登录页打不开，请再试一次。")

    def test_cancelled(self):
        for how in ("here", "on the page"):
            browser = self.probe("call", "signIn")
            page = browser.next(lambda line: "open" in line)["open"]
            self.assertEqual(self.state()["phase"], "signingIn")
            if how == "here":
                self.result("cancelSignIn")
            else:
                self.assertTrue(self.result("answer", address=self.site.agree(page, error="access_denied")))
            self.assertEqual(browser.rest()[-1]["result"], False)
            state = self.state()
            self.assertEqual((state["phase"], state["error"]), ("signedOut", None))
        self.assertEqual(self.site.paths, [])

    def test_a_wrong_answer(self):
        """Every web page can open such an address: it ends nothing, and the right one still arrives."""
        browser = self.probe("call", "signIn")
        page = browser.next(lambda line: "open" in line)["open"]
        for wrong in ("xsime://sign-in?code=x&state=another", "xsime://elsewhere?code=x", "https://sign-in/?code=x", "nonsense"):
            self.assertEqual(self.probe("answer", wrong).rest(), [False], wrong)
            state = self.state()
            self.assertEqual((state["phase"], state["error"]), ("signingIn", None), wrong)
        self.assertEqual(self.site.paths, [])
        self.assertEqual(self.probe("answer", self.site.agree(page)).rest(), [True])
        self.assertEqual(browser.rest()[-1]["result"], True)
        self.assertEqual(self.state()["phase"], "signedIn")

    def test_one_process_for_all(self):
        probes = [self.probe("call", "state") for _ in range(8)]
        for probe in probes:
            self.assertTrue(probe.rest()[-1]["ok"])
        self.assertEqual(len(self.helpers()), 1)

    def test_its_place_is_the_users_alone(self):
        self.state()
        place = self.place()
        self.assertEqual(place.parent, self.root / "run")
        self.assertEqual((place.stat().st_uid, place.stat().st_mode & 0o777), (os.getuid(), 0o700))
        self.assertEqual((place / "socket").stat().st_mode & 0o077, 0)
        # A name without a file is seen by every program on the same network, also from a sandbox.
        self.assertEqual([line for line in Path("/proc/net/unix").read_text().splitlines() if "@org.scholay" in line], [])

    def test_a_name_taken_by_somebody_else(self):
        name = "org.scholay.rimes.account." + hashlib.sha256(self.env["RIMES_USER_DIR"].encode()).hexdigest()[:32]
        with socket.socket(socket.AF_UNIX) as stranger:
            stranger.bind("\0" + name)
            stranger.listen()
            stranger.settimeout(0)
            self.assertEqual(self.state()["phase"], "signedOut")
            self.assertRaises(BlockingIOError, stranger.accept)  # and nothing was told to it

    def test_a_folder_that_others_can_change_is_not_used(self):
        self.env["RIMES_USER_DIR"] = str(self.root / "data" / ("long" * 30))  # longer than the name of a socket may be
        for how in ("open to others", "of somebody else", "none"):
            if how == "none":
                del self.env["XDG_RUNTIME_DIR"]
            else:
                self.env["XDG_RUNTIME_DIR"] = str(self.root / "run") if how == "open to others" else "/"
                (self.root / "run").chmod(0o777)
            self.assertEqual(self.state()["phase"], "signedOut")
            self.assertEqual(list((self.root / "run").glob("xsime*")), [], how)
            self.assertEqual(self.place().stat().st_mode & 0o777, 0o700, how)
            self.assertEqual(len(self.helpers()), 1)  # they all come to the same place

    def test_two_at_once(self):
        for _ in range(3):
            started = [subprocess.Popen([HELPER], env=self.env) for _ in range(6)]
            self.assertTrue(self.call("state")["ok"])
            self.until(lambda: sum(process.poll() is None for process in started) == 1)
            self.assertEqual({process.poll() for process in started}, {0, None})
            self.assertEqual(len(self.helpers()), 1)
            for process in started:
                process.kill()
                process.wait()

    def test_killed(self):
        self.state()
        left = self.place() / "socket"
        old = self.helpers()
        self.end_helper()
        self.until(lambda: not self.helpers())
        self.assertTrue(left.is_socket())
        started = time.monotonic()
        self.assertEqual(self.state()["phase"], "signedOut")
        self.assertLess(time.monotonic() - started, 3)
        self.assertEqual(len(self.helpers()), 1)
        self.assertNotEqual(self.helpers(), old)

    def test_only_what_our_programs_ask_for(self):
        for name in ("start", "stop", "refresh", "scan", "inboxHasRoom", "settingsChanged", "words", "nonsense", ""):
            reply = self.call(name, text="x", device="x", on=True)
            self.assertEqual((reply["ok"], reply["message"]), (False, "no such call"), name)

    def test_only_what_can_be_watched(self):
        watch = self.probe("watch", "nonsense")
        self.assertEqual(watch.rest(), [{"ended": True}])

    def test_a_watch_that_is_none(self):
        """It is answered like every call that there is none of, and does not keep the process."""
        self.env["RIMES_ACCOUNT_QUIET_MS"] = "300"
        for what in ({"for": 1}, {"for": None}, {"for": "nonsense"}, ["account"], 7):
            self.state()
            with socket.socket(socket.AF_UNIX) as line:
                line.settimeout(5)
                line.connect(str(self.place() / "socket"))
                line.sendall(json.dumps({"call": "watch", "arguments": what}).encode() + b"\n")
                got = b""
                while block := line.recv(65536):
                    got += block
            self.assertEqual([json.loads(word) for word in got.splitlines()][1:], [{"error": {"kind": "argument", "code": "argument", "message": "no such call"}}], what)
            self.until(lambda: not self.helpers())

    def test_it_ends_when_nobody_needs_it(self):
        self.env["RIMES_ACCOUNT_QUIET_MS"] = "300"
        watch = self.probe("watch")
        watch.next()
        time.sleep(2)
        self.assertEqual(len(self.helpers()), 1)  # the page is open
        watch.stop()
        self.until(lambda: not self.helpers())

    def test_it_ends_with_the_session(self):
        self.state()
        self.bus.kill()
        self.until(lambda: not self.helpers())

    def test_an_update_replaces_it(self):
        program = self.root / "rimes-account"
        shutil.copy(HELPER, program)
        self.env["RIMES_ACCOUNT"] = str(program)
        self.state()
        program.unlink()  # as dpkg does
        shutil.copy(HELPER, program)
        self.state()
        [now] = self.helpers()
        self.assertEqual(os.readlink(f"/proc/{now}/exe"), str(program))

    def test_a_stranger_address_is_refused(self):
        self.env["RIMES_ACCOUNT_ADDRESS"] = "http://example.test:80"
        done = subprocess.run([HELPER], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        self.assertEqual(done.returncode, 1)

    def test_a_missing_program_is_said(self):
        self.env["RIMES_ACCOUNT"] = str(self.root / "nothing")
        started = time.monotonic()
        reply = self.call("state")
        self.assertEqual((reply["ok"], reply["kind"]), (False, "unavailable"))
        self.assertLess(time.monotonic() - started, 15)


class SignedIn(AccountTest):
    def test_the_last_word_is_the_newest(self):
        """A page that is opened while something changes is not left with what was before."""
        self.sign_in()
        path = str(self.place() / "socket")

        def last(line, wanted):
            """The last word, which is waited for if it is not the wanted one."""
            got, end = line.recv(1 << 20), time.monotonic() + 3
            while True:
                words = [json.loads(word) for word in got.splitlines(keepends=True) if word.endswith(b"\n")]
                # The greeting is the first. Nothing is told twice.
                if (len(words) > 1 and words[-1]["state"] == wanted) or time.monotonic() > end:
                    return words[-1]["state"]
                with contextlib.suppress(TimeoutError):
                    got += line.recv(65536)

        for turn in range(15):
            lines = [socket.socket(socket.AF_UNIX) for _ in range(20)]
            for line in lines:
                line.connect(path)
                line.settimeout(0.05)
            lines[0].settimeout(15)
            for step, line in enumerate(lines[1:]):
                if step == turn:
                    lines[0].sendall(json.dumps({"call": "setImprovement", "arguments": {"on": turn % 2 == 1}}).encode() + b"\n")
                line.sendall(b'{"call": "watch"}\n')
                time.sleep(0.0003)
            self.until(lambda: b"result" in lines[0].recv(65536))
            now = self.state()
            time.sleep(0.2)  # whatever is still on its way
            states = [last(line, now) for line in lines[1:]]
            for line in lines:
                line.close()
            self.assertEqual([state for state in states if state != now], [], turn)

    def test_signing_in_and_out(self):
        watch = self.probe("watch")
        self.sign_in()
        state = watch.next(lambda line: line["state"]["phase"] == "signedIn" and line["state"]["ai"])["state"]
        self.assertEqual((state["name"], state["hasPassword"], state["improvement"]), ("reader@example.test", True, True))
        self.assertTrue(state["membership"] and state["ai"]["isOffered"])
        self.assertEqual(len(state["ai"]["allowance"]), 1)
        settings = self.settings()
        self.assertEqual((settings["activeConnector"], settings["activeProvider"]), ("openai-compatible", BUILT_IN))
        self.assertNotIn("credential", settings["providers"][0])
        # The tokens are in the keyring and nowhere else.
        for file in self.root.rglob("*"):
            if file.is_file() and "keyrings" not in file.parts:
                self.assertNotIn(b"stand-in-", file.read_bytes(), file)
        for file in (self.root / "data/service").rglob("*"):
            self.assertEqual(file.stat().st_mode & 0o077, 0, file)
        # Another process of the same user finds the sign-in again.
        self.end_helper()
        self.assertTrue(self.ask(sse(delta("好"), *END))[-1]["success"])
        self.result("showAccount")
        self.assertEqual(self.state()["phase"], "signedIn")
        self.result("signOut")
        self.until(lambda: self.providers() == [])
        self.assertEqual(self.settings()["activeProvider"], "")
        self.assertIn("POST /api/account/token/revoke", self.site.paths)

    def test_a_server_of_the_users_own(self):
        own = Site()
        self.addCleanup(own.server.server_close)
        self.sign_in()
        self.assertTrue(self.state()["server"]["isOfficial"])
        # An address that cannot be used changes nothing, and says why.
        self.assertFalse(self.result("useServer", address="http://example.org"))
        state = self.state()
        self.assertEqual((state["phase"], state["server"]["isOfficial"]), ("signedIn", True))
        self.assertIn("https://", state["error"]["message"])
        self.assertFalse((self.root / "data/service/server-address").exists())
        self.result("clearError")

        # Changing it signs out where the account was, and the address is kept for the next process.
        self.assertTrue(self.result("useServer", address=own.address + "/"))
        state = self.state()
        self.assertEqual((state["phase"], state["server"]["isOfficial"], state["server"]["address"]), ("signedOut", False, own.address))
        self.assertIn(own.address.removeprefix("http://"), state["signedOutNote"])
        self.assertIn("POST /api/account/token/revoke", self.site.paths)
        kept = self.root / "data/service/server-address"
        self.assertEqual(kept.read_text(), own.address)
        self.assertEqual(kept.stat().st_mode & 0o077, 0)
        self.end_helper()
        self.assertEqual(self.state()["server"]["address"], own.address)

        # Signing in goes there. Nobody is a member there, and 犀术AI is not asked for.
        asked = len(self.site.paths)
        browser = self.probe("call", "signIn")
        page = browser.next(lambda line: "open" in line)["open"]
        self.assertTrue(page.startswith(own.address + "/account/authorize/?"), page)
        self.assertTrue(self.result("answer", address=own.agree(page)))
        self.assertEqual(browser.rest()[-1]["result"], True)
        self.result("load")
        state = self.state()
        self.assertEqual((state["phase"], state["server"]["isOfficial"]), ("signedIn", False))
        self.assertFalse(state.get("membership"))
        self.assertIsNone(state["ai"])
        self.assertIsNone(state["improvement"])
        self.assertNotIn(BUILT_IN, self.providers())
        self.assertFalse([path for path in own.paths if "/api/ai/" in path], own.paths)
        self.assertEqual(len(self.site.paths), asked, "the official service heard of it")

        # An empty field is the official service again.
        self.assertTrue(self.result("useServer", address=" "))
        state = self.state()
        self.assertEqual((state["phase"], state["server"]["isOfficial"]), ("signedOut", True))
        self.assertFalse(kept.exists())
        self.assertIn("POST /api/account/token/revoke", own.paths)

    def test_the_window_is_closed_while_the_browser_is_open(self):
        browser = self.probe("call", "signIn")
        page = browser.next(lambda line: "open" in line)["open"]
        browser.process.kill()
        time.sleep(0.5)
        self.assertTrue(self.result("answer", address=self.site.agree(page)))
        self.until(lambda: self.state()["phase"] == "signedIn")

    def test_a_provider_of_the_users_own_stays(self):
        self.probe("own-provider").rest()
        self.sign_in()
        self.until(lambda: BUILT_IN in self.providers())
        self.assertEqual(self.settings()["activeProvider"], OWN)
        self.assertEqual(self.asks("builtin.polisher")[0], "codex-cli")
        self.result("signOut")
        self.until(lambda: self.providers() == [OWN])
        self.assertEqual(self.settings()["activeProvider"], OWN)

    def test_what_was_in_use_before_comes_back(self):
        self.probe("own-provider").rest()
        self.probe("choose", "builtin.latex", "claude-code-cli").rest()
        self.sign_in()
        self.until(lambda: BUILT_IN in self.providers())
        self.probe("use-built-in").rest()
        self.assertEqual([self.asks(plugin) for plugin in WRITERS], [(API, BUILT_IN)] * 3)
        for _ in range(2):
            self.result("signOut")
            self.until(lambda: self.providers() == [OWN])
            self.assertEqual(self.settings()["activeProvider"], OWN)
            self.assertEqual([self.asks(plugin)[0] for plugin in WRITERS], ["codex-cli", "claude-code-cli", "codex-cli"])
            # The next sign-in finds a Provider of the user's own.
            self.sign_in()
            self.until(lambda: BUILT_IN in self.providers())
            self.assertEqual(self.settings()["activeProvider"], OWN)

    def test_a_new_computer(self):
        self.assertEqual(self.probe("use").rest(), ["no plug-in"])
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        # Nobody chose ChatGPT, and it cannot answer: every text plug-in asks 犀术AI, once it is there.
        self.assertEqual([self.asks(plugin) for plugin in WRITERS], [(API, BUILT_IN)] * 3)
        self.assertEqual(self.settings()["plugins"]["builtin.lexicon-review"]["scoringConnector"], API)
        self.assertEqual([self.probe("use", *plugins).rest() for plugins in ((), ("builtin.stream-input",), ("builtin.polisher",), ("builtin.openai-compatible",))],
                         [["no plug-in"], ["no plug-in"], ["used"], ["used"]])
        self.assertTrue(self.ask(sse(delta('{"blocks":[{"text":"好"}]}'), *END), words=("polish", "原文"))[-1]["success"])
        self.result("signOut")
        self.until(lambda: self.providers() == [])
        self.assertEqual([self.asks(plugin) for plugin in WRITERS], [("codex-cli", "")] * 3)
        self.assertNotIn("connector", self.settings()["plugins"]["builtin.polisher"])

    def test_whom_the_user_chose_stays(self):
        self.probe("choose", "builtin.polisher", "claude-code-cli").rest()
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        self.assertEqual([self.asks(plugin)[0] for plugin in WRITERS], ["claude-code-cli", API, API])
        self.assertEqual(self.probe("use", "builtin.polisher").rest(), ["unused"])

    def test_chatgpt_is_there_or_cannot_be_read(self):
        folder = self.root / "data/ai/codex-home"
        folder.mkdir(parents=True)
        for each in (folder, folder.parent):
            each.chmod(0o700)
        file = folder / "auth.json"
        for text, mode in (('{"auth_mode": "chatgpt", "tokens": {"access_token": "x", "refresh_token": "x"}}', 0o600), ("{}", 0o644), ("half a fi", 0o600)):
            file.write_text(text)
            file.chmod(mode)
            self.sign_in()
            self.until(lambda: self.providers() == [BUILT_IN])
            self.assertEqual((self.settings()["activeProvider"], self.asks("builtin.polisher")[0]), ("", "codex-cli"), text)
            self.result("signOut")
            self.until(lambda: self.providers() == [])

    def test_not_a_member(self):
        self.site.membership, self.site.ai_off = None, True
        self.sign_in()
        state = self.until(lambda: (now := self.state())["ai"] and now)
        self.assertEqual((state["membership"], state["ai"]["isOffered"]), (None, False))
        self.assertTrue(state["ai"]["none"])
        for word in ("购买", "开通", "升级", "续费", "订阅", "兑换"):
            self.assertNotIn(word, json.dumps(state, ensure_ascii=False))
        self.assertEqual(self.providers(), [])

    def test_the_service_has_not_said_yet_what_it_offers(self):
        self.site.ai_silent = True
        self.sign_in()
        self.result("load")
        state = self.state()
        self.assertEqual((state["phase"], state["ai"], self.providers()), ("signedIn", None, []))
        self.site.ai_silent = False
        self.result("load")
        self.assertTrue(self.state()["ai"]["isOffered"])
        self.until(lambda: self.providers() == [BUILT_IN])
        # Another sign-in it says nothing about does not take 犀术AI away.
        self.site.end_sign_ins()
        self.site.ai_silent = True
        self.sign_in()
        self.assertEqual((self.state()["ai"], self.providers()), (None, [BUILT_IN]))

    def test_offline(self):
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        self.site.close()
        self.result("load")
        state = self.state()
        self.assertEqual((state["phase"], state["error"]["message"]), ("signedIn", "无法连接服务，请检查网络后再试。"))
        self.assertEqual(self.providers(), [BUILT_IN])
        self.assertEqual(self.probe("plain", "你好").rest()[-1]["message"], "无法连接犀术AI 的服务，请稍后再试")
        # Also from a cold start: who is signed in is known without the network.
        self.end_helper()
        self.result("showAccount")
        self.assertEqual(self.state()["phase"], "signedIn")
        self.assertEqual(self.providers(), [BUILT_IN])
        self.site.open()
        self.assertTrue(self.ask(sse(delta("好"), *END))[-1]["success"])

    def test_the_session_ended(self):
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        self.site.end_sign_ins()
        last = self.probe("plain", "你好").rest()[-1]
        self.assertEqual((last["success"], last["message"]), (False, "登录已失效，请在 App 里重新登录"))
        state = self.state()
        self.assertEqual((state["phase"], bool(state["error"]["message"])), ("signedOut", True))
        self.until(lambda: self.providers() == [])

    def test_the_switch_and_the_conversations(self):
        self.sign_in()
        self.assertTrue(self.result("setImprovement", on=False))
        self.assertEqual((self.site.improve, self.state()["improvement"]), (False, False))
        self.assertTrue(self.result("forgetConversations"))
        self.assertEqual(self.site.forgotten, 1)
        self.site.close()
        self.assertFalse(self.result("forgetConversations"))
        self.assertTrue(self.state()["error"]["message"])

    def test_deleting_the_account(self):
        self.sign_in()
        self.assertFalse(self.result("deleteAccount", password="wrong"))
        state = self.state()
        self.assertEqual((state["phase"], state["error"]["message"]), ("signedIn", "密码不正确。"))
        self.assertTrue(self.result("deleteAccount", password=PASSWORD))
        state = self.state()
        self.assertEqual((state["phase"], state["deleted"], self.site.deleted), ("signedOut", True, True))
        self.until(lambda: self.providers() == [])

    def test_two_data_folders_are_two_accounts(self):
        self.sign_in()
        first = self.env["RIMES_USER_DIR"]
        self.env["RIMES_USER_DIR"] = str(self.root / "data2")
        self.result("showAccount")
        self.assertEqual(self.state()["phase"], "signedOut")
        self.end_helper()
        self.env["RIMES_USER_DIR"] = first


class BuiltInAI(AccountTest):
    def setUp(self):
        super().setUp()
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])

    def test_an_answer_that_grows(self):
        lines = self.ask(sse(delta("想", "thinking")), 0.2, sse(delta("第一")), 0.2, sse(delta("第二"), *END))
        self.assertEqual([line["message"] for line in lines if line["message"]][:2], ["正在连接犀术AI", "模型正在思考"])
        self.assertIn("第一", [line["text"] for line in lines])
        self.assertEqual((lines[-1]["success"], lines[-1]["text"]), (True, "第一第二"))
        body = self.site.asked[-1]
        self.assertNotIn("request_source", body)
        self.assertEqual(body["model"], "xsime-ai")
        self.assertNotIn("想", json.dumps(lines, ensure_ascii=False))

    def test_a_plugin(self):
        lines = self.ask(sse(delta('{"blocks":[{"text":"更好的文字"}]}'), *END), words=("polish", "原文"))
        self.assertEqual((lines[-1]["success"], lines[-1]["text"]), (True, "更好的文字"))
        self.assertIn("正在连接 犀术AI", lines[0]["message"])

    def test_what_is_typed_is_not_sent(self):
        stream = "builtin.stream-input"
        self.assertEqual(self.asks(stream), (API, ""))  # as with no AI at all: 意识流输入 says so before it asks
        self.assertEqual([line["success"] for line in self.probe("stream", "nihao").rest()], [False])
        # With a Provider of the user's own it goes on, whoever answers the text plug-ins.
        self.probe("own-provider").rest()
        self.assertEqual(self.asks(stream), (API, OWN))
        self.probe("use-built-in").rest()
        self.assertEqual((self.asks("builtin.polisher"), self.asks(stream)), ((API, BUILT_IN), (API, OWN)))
        self.assertEqual(self.site.asked, [])

    def test_a_refused_text_is_taken_back(self):
        refusal = sse({"type": "error", "error": {"code": "ai_content_refused", "message": "x"}})
        lines = self.ask(sse(delta("不该留下")), 0.3, refusal)
        self.assertEqual((lines[-1]["success"], lines[-1]["text"]), (False, ""))

    def test_used_up(self):
        self.site.remaining = 0
        self.site.windows = [{"period": "day", "limit": 300, "remaining": 0, "resetsAt": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 7200))}]
        last = self.ask(status=429, body={"error": {"code": "ai_daily_limit", "message": "x"}})[-1]
        self.assertFalse(last["success"])
        self.assertRegex(last["message"], "^犀术AI 今天的次数已用完，.*恢复$")

    def test_other_refusals(self):
        for status, code, words in ((403, "ai_membership_required", "犀术AI 暂未开放，可改用自己的 AI 服务"),
                                    (429, "ai_rate_limited", "请求太频繁，请等一分钟再试"), (503, "upstream", "犀术AI 暂时不可用，请稍后再试")):
            self.assertEqual(self.ask(status=status, body={"error": {"code": code, "message": "x"}})[-1]["message"], words)
        self.assertEqual(self.ask(sse(delta("半句")))[-1]["message"], "犀术AI 的回答没有完整结束，请重试")

    def test_stopping(self):
        self.site.answers = [(200, [sse(delta("开头")), *(piece for _ in range(200) for piece in (0.05, sse(delta("。"))))])]
        probe = self.probe("plain", "你好")
        probe.next(lambda line: line["text"].startswith("开头"))
        probe.process.stdin.close()
        self.assertEqual(probe.rest()[-1]["message"], "生成已取消")
        self.until(lambda: self.site.lost == 1)  # the service is not left talking


class Keyring(AccountTest):
    def test_locked(self):
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        self.end_helper()
        self.lock()
        self.result("showAccount")
        state = self.state()
        words = "系统的密码库（钥匙环）没有解锁，读不到保存的登录。请解锁后再试。"
        self.assertEqual((state["loaded"], state["error"]["message"]), (False, words))
        self.assertEqual(self.probe("plain", "你好").rest()[-1]["message"], words)
        # Nothing is lost, and nothing is thrown away.
        self.assertEqual(self.providers(), [BUILT_IN])
        self.keyring.kill()
        self.keyring.wait()
        self.unlock()
        self.result("load")
        self.assertEqual(self.state()["phase"], "signedIn")
        for file in (self.root / "data").rglob("*"):
            if file.is_file():
                self.assertNotIn(b"stand-in-", file.read_bytes(), file)


class NoKeyring(AccountTest):
    has_keyring = False

    def test_said_and_nothing_kept_in_a_file(self):
        self.result("showAccount")
        state = self.state()
        self.assertFalse(state["loaded"])
        self.assertIn("没有可用的密码库", state["error"]["message"])
        self.assertEqual(self.site.paths, [])


class PracticePages:
    """What the user does on the pages of the practice service, and its owner at the Center."""

    def __init__(self):
        self.browser = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor())
        self.email, self.password = f"linux-{secrets.token_hex(6)}@example.test", f"stand-in-only-{secrets.token_hex(8)}"
        self.csrf, self.is_registered = "", False

    def call(self, path, body=None):
        headers = {"Content-Type": "application/json", "Origin": PRACTICE, "X-RSSD-CSRF": self.csrf}
        request = urllib.request.Request(PRACTICE + path, None if body is None else json.dumps(body).encode(), headers)
        try:
            with self.browser.open(request, timeout=20) as answer:
                return json.load(answer)
        except urllib.error.HTTPError as error:
            raise AssertionError(f"{path}: {error.read().decode()}") from None

    def agree(self, page):
        session = self.call("/api/account/session")
        self.csrf = session.get("csrf", "")
        if not session.get("account"):
            self.call("/local/counts/clear", {})
            self.call("/api/account/sign-in" if self.is_registered else "/api/account/register", {"email": self.email, "password": self.password})
            self.is_registered = True
        query = {name: values[0] for name, values in parse_qs(urlsplit(page).query).items()}
        asked = {"clientId": query["client_id"], "redirectUri": query["redirect_uri"], "codeChallenge": query["code_challenge"],
                 "codeChallengeMethod": query["code_challenge_method"], "state": query["state"]}
        self.call("/api/account/authorize/check", asked)
        return self.call("/api/account/authorize", asked)["callback"]


@unittest.skipUnless(PRACTICE, "XSIME_E2E_URL is not set")
class Practice(AccountTest):
    """The same programs against the service's own code."""

    def setUp(self):
        super().setUp()
        self.env["RIMES_ACCOUNT_ADDRESS"] = PRACTICE
        self.site = PracticePages()

    def ask(self, text, *words):
        return self.probe(*(words or ("plain",)), text).rest()

    def test_an_account_from_beginning_to_end(self):
        self.sign_in()
        self.until(lambda: self.providers() == [BUILT_IN])
        state = self.state()
        self.assertEqual((state["name"], state["membership"], state["hasPassword"]), (self.site.email, None, True))
        self.assertTrue(state["ai"]["allowance"])
        lines = self.ask("请润色这句话")
        self.assertTrue(lines[-1]["success"], lines)
        self.assertIn("请润色这句话", lines[-1]["text"])
        self.assertGreater(len({line["text"] for line in lines}), 2, "it does not grow")
        refused = "这段内容没有通过审核，请换个说法再试。"
        for word in ("#refuse-input", "#refuse-output"):
            last = self.ask(f"你好 {word}")[-1]
            self.assertEqual((last["success"], last["text"], last["message"]), (False, "", refused))
        self.site.call("/local/membership", {"email": self.site.email, "until": "2099-01-01T00:00:00Z"})
        self.result("load")
        self.assertTrue(self.state()["membership"])
        for is_on in (False, True):
            self.assertTrue(self.result("setImprovement", on=is_on))
            self.result("load")
            self.assertEqual(self.state()["improvement"], is_on)
        self.assertTrue(self.result("forgetConversations"))
        self.site.call("/local/settings", {"ai": {"settings": {"dailySignedIn": 1, "dailyMember": 1}}})
        self.assertRegex(self.ask("你好")[-1]["message"], "^犀术AI 今天的次数已用完，.*恢复$")
        self.site.call("/local/sign-out", {"email": self.site.email})
        self.assertFalse(self.ask("你好")[-1]["success"])
        state = self.state()
        self.assertEqual(state["phase"], "signedOut")
        self.assertTrue(state["error"]["message"])
        self.until(lambda: self.providers() == [])
        self.sign_in()
        self.assertFalse(self.result("deleteAccount", password="wrong"))
        self.assertTrue(self.result("deleteAccount", password=self.site.password))
        self.assertTrue(self.state()["deleted"])


if __name__ == "__main__":
    unittest.main()
