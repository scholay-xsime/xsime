"""A private desktop for tests that press the real buttons of the real programs.

Run under `dbus-run-session --config-file=platforms/linux/ime/tests/portal_fixture_bus.conf -- xvfb-run -a`.
The programs are the built ones, unchanged. A small GTK module (window_probe.cpp)
only tells where a button is; the press itself comes from the X server's mouse.
"""
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import uuid

HERE = Path(__file__).resolve().parent


def wait(check, detail, seconds=10):
    until = time.monotonic() + seconds
    last = None
    while True:
        try:
            last = check()
            if last:
                return last
        except (OSError, ValueError, KeyError, IndexError, subprocess.CalledProcessError) as error:
            last = repr(error)
        if time.monotonic() > until:
            raise AssertionError(f"{detail() if callable(detail) else detail}; last={last!r}")
        time.sleep(0.03)


class Program:
    """The windows of one running program."""

    def __init__(self, desktop, name):
        self.desktop, self.name = desktop, name

    def tree(self):
        for path in sorted(self.desktop.probes.glob(self.name + "-*.sock")):
            try:
                with socket.socket(socket.AF_UNIX) as peer:
                    peer.settimeout(5)
                    peer.connect(str(path))
                    parts = []
                    while part := peer.recv(1 << 20):
                        parts.append(part)
                return json.loads(b"".join(parts))
            except (ConnectionRefusedError, FileNotFoundError):
                continue
        return []

    def find(self, rows=None, inside=None, **want):
        """Rows that match: label, text, name, type, title, cls, button, enabled, shown, contains."""
        rows = self.tree() if rows is None else rows
        contains, cls, shown = want.pop("contains", None), want.pop("cls", None), want.pop("shown", True)

        def within(row):
            while row["parent"] >= 0:
                row = rows[row["parent"]]
                if row["name"] == inside or row.get("title") == inside:
                    return True
            return False

        return [row for row in rows
                if all(row.get(key) == value for key, value in want.items())
                and (contains is None or contains in row["text"] or contains in row["label"])
                and (cls is None or cls in row["classes"])
                and (not shown or "at" in row) and (inside is None or within(row))]

    def one(self, seconds=10, **want):
        """The first match, once it stays at one place."""
        def steady():
            first = self.find(**want)
            if not first:
                return None
            time.sleep(0.03)
            second = self.find(**want)
            return second[0] if second and second[0].get("at") == first[0].get("at") else None
        return wait(steady, lambda: f"{self.name} does not show {want}: {self.words()}", seconds)

    def gone(self, seconds=10, **want):
        wait(lambda: not self.find(**want), lambda: f"{self.name} still shows {want}", seconds)

    def words(self):
        """Everything that can be read now, for messages of a failed test."""
        return [row["text"] or row["label"] for row in self.find() if row["text"] or row["label"]]

    def windows(self):
        return [row["title"] for row in self.find(shown=False) if row["parent"] < 0]

    def click(self, times=1, seconds=10, **want):
        want.setdefault("enabled", True)
        row = self.one(seconds, **want)
        self.desktop.point(*row["at"], times=times)
        return row

    def fill(self, text, **want):
        """Replace the text of a field as a person does; `paste` for Chinese."""
        self.click(**want)
        self.desktop.key("ctrl+a")
        self.desktop.paste(text)
        want.pop("enabled", None)
        want.pop("text", None)
        wait(lambda: self.find(text=text, **want), lambda: f"{want} did not take the text: {self.words()}")

    def choices(self, **want):
        """Open a choice box, look that its list can be read, and close it again."""
        self.click(**want)
        self.one(type="GtkMenuItem")
        rows = self.find(type="GtkMenuItem")
        x, y = rows[-1]["box"][:2]
        assert not self.desktop.shows_color({"at": [x + 4, y + 4]}, "#ffffff"), "light words on a white list"
        self.desktop.key("Escape")
        self.gone(type="GtkMenuItem")
        return [row["label"] for row in rows]

    def reveal(self, over, up=False, notches=1, seconds=10, **want):
        """Turn the wheel over a named widget until something in it can be seen."""
        def seen():
            if self.find(**want):
                return True
            self.desktop.point(*self.one(name=over)["at"], times=0)
            self.desktop.run("xdotool", "click", "--delay", 10, "--repeat", notches, 4 if up else 5)
            return False
        wait(seen, lambda: f"{want} cannot be scrolled into view: {self.words()}", seconds)

    def nameless(self):
        """Buttons a screen reader could not announce. The one in a choice box is a part of the box."""
        return [f'{row["type"]}#{row["name"]} {row["classes"]} at {row["box"]}' for row in self.find(button=True, shown=False)
                if not row["label"].strip() and "combo" not in row["classes"]]


class Desktop:
    def __init__(self, build, shared=None, clock_program=None):
        self.build, self.shared, self.clock_program = Path(build).resolve(), shared and Path(shared).resolve(), clock_program
        self.processes, self.logs, self.named = [], [], {}

    def __enter__(self):
        assert os.environ.get("DISPLAY") and os.environ.get("DBUS_SESSION_BUS_ADDRESS"), "use a private display and bus"
        self.folder = tempfile.TemporaryDirectory(prefix="xsime-live-")
        self.root = Path(self.folder.name)
        self.user, self.home, self.probes = self.root / "user", self.root / "home", self.root / "probes"
        self.output = self.root / "logs"
        bus = os.environ["DBUS_SESSION_BUS_ADDRESS"]
        self.env = dict(os.environ, HOME=str(self.home), XDG_RUNTIME_DIR=str(self.root / "runtime"),
                        XDG_CONFIG_HOME=str(self.root / "config"), XDG_DATA_HOME=str(self.root / "data"),
                        XDG_CACHE_HOME=str(self.root / "cache"), XDG_STATE_HOME=str(self.root / "state"),
                        RIMES_USER_DIR=str(self.user), RIMES_LOG_DIR=str(self.output),
                        GTK_IM_MODULE="fcitx", QT_IM_MODULE="fcitx", XMODIFIERS="@im=fcitx", NO_AT_BRIDGE="1",
                        LC_ALL="C.UTF-8", GTK_MODULES=str(self.build / "librimes-window-probe.so"),
                        XSIME_WINDOW_PROBE=str(self.probes), DBUS_SYSTEM_BUS_ADDRESS=bus,
                        RIMES_BUFFER_UI=str(self.build / "rimes-buffer"), RIMES_CAPSULE_UI=str(self.build / "rimes-capsule"),
                        RIMES_BUFFER_AUTO_CAPTURE="0", PATH=f"{self.build}:{os.environ['PATH']}")
        for name in ("WAYLAND_DISPLAY", "SHELL"):
            self.env.pop(name, None)
        if not self.shared:
            # Enough for a loaded input method; words are not the subject here.
            self.shared = self.root / "shared"
            self.shared.mkdir()
            (self.shared / "default.yaml").write_text("schema_list: []\n")
        self.env["RIMES_SHARED_DIR"] = str(self.shared)
        for name in ("HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME",
                     "RIMES_USER_DIR", "RIMES_LOG_DIR", "XSIME_WINDOW_PROBE"):
            Path(self.env[name]).mkdir(mode=0o700, parents=True, exist_ok=True)
        if self.clock_program:
            self.clock = self.root / "clock"
            self.clock.write_bytes(struct.pack("q", 0))
            self.env.update(LD_PRELOAD=str(self.build / "librimes-clock-shift.so"), XSIME_CLOCK_SHIFT=str(self.clock),
                            XSIME_CLOCK_PROGRAM=self.clock_program)
        try:
            self.session = self.start("session", "python3", HERE / "session_fixture.py", stdin=subprocess.PIPE)
            wait(lambda: "ready" in self.log("session"), "session fixture")
            plain = dict(self.env, GTK_IM_MODULE="gtk-im-context-simple")
            plain.pop("LD_PRELOAD", None)
            self.start("window-manager", "xfwm4", "--compositor=off", env=plain)
            subprocess.run([sys.executable, HERE.parents[3] / "capsule/tests/window_manager_probe.py"], env=plain,
                           check=True, timeout=30)
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise
        return self

    def __exit__(self, kind, error, trace):
        if kind:
            self.report()
        for process in reversed(self.processes.copy()):
            self.stop(process)
        for log in self.logs:
            log.close()
        # A program started by Fcitx may still write while it ends.
        for _ in range(20):
            try:
                self.folder.cleanup()
                break
            except OSError:
                time.sleep(0.1)

    def report(self):
        keep = os.environ.get("XSIME_TEST_ARTIFACTS")
        for name in self.named:
            print(f"---- {name}\n{self.log(name)[-3000:]}", file=sys.stderr)
        if keep:
            Path(keep).mkdir(parents=True, exist_ok=True)
            self.picture(Path(keep) / (Path(sys.argv[0]).stem + "-failed.png"))
            shutil.copytree(self.output, Path(keep) / Path(sys.argv[0]).stem, dirs_exist_ok=True)

    def picture(self, path):
        subprocess.run(["import", "-silent", "-window", "root", str(path)], env=self.env, timeout=20, check=False)

    def shows_color(self, row, color):
        """Whether the middle of a widget is drawn in this colour, such as #ff00ff."""
        x, y = row["at"]
        picture = self.root / "pixel.png"
        self.run("import", "-silent", "-window", "root", "-crop", f"3x3+{x - 1}+{y - 1}", "+repage", picture)
        return color.lower() in self.run("convert", picture, "-depth", "8", "-format", "%c", "histogram:info:").lower()

    def empty(self, x, y, width, height):
        """Whether nothing at all is drawn in this part of the screen."""
        picture = self.root / "part.png"
        self.run("import", "-silent", "-window", "root", "-crop", f"{width}x{height}+{x}+{y}", "+repage", picture)
        return self.run("convert", picture, "-format", "%k", "info:").strip() == "1"

    def log(self, name):
        return (self.output / (name + ".log")).read_text(errors="replace")

    def start(self, name, *command, env=None, **options):
        log = (self.output / (name + ".log")).open("w")
        self.logs.append(log)
        process = subprocess.Popen([str(part) for part in command], env=env or self.env, stdout=log, stderr=log, text=True, **options)
        self.processes.append(process)
        self.named[name] = process
        return process

    def stop(self, process):
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if process in self.processes:
            self.processes.remove(process)

    def run(self, *command, seconds=20, **options):
        return subprocess.run([str(part) for part in command], env=self.env, check=True, capture_output=True, text=True,
                              timeout=seconds, **options).stdout.strip()

    def program(self, name):
        return Program(self, name)

    # The person at the desk.
    def point(self, x, y, times=1):
        if self.pointer() != (x, y):
            self.run("xdotool", "mousemove", "--sync", x, y)
        if times:
            self.run("xdotool", "click", "--repeat", times, "--delay", 60, 1)

    def pointer(self):
        fields = dict(part.split(":") for part in self.run("xdotool", "getmouselocation").split())
        return int(fields["x"]), int(fields["y"])

    def key(self, *keys):
        self.run("xdotool", "key", "--clearmodifiers", "--delay", 30, *keys)

    def type(self, text):
        self.run("xdotool", "type", "--clearmodifiers", "--delay", 30, text)

    def copy(self, program, kind, value):
        """Another program puts text, a picture or a file on the clipboard."""
        for process in [p for name, p in self.named.items() if name.startswith("copy-")]:
            self.stop(process)
        name = f"copy-{len(self.logs)}"
        self.start(name, sys.executable, HERE / "clipboard_owner.py", program, kind, value)
        wait(lambda: "ready" in self.log(name), "clipboard owner")
        return name

    def paste(self, text):
        self.copy("public-notes", "text", text)
        self.key("ctrl+v")

    def window(self, title):
        return wait(lambda: self.run("xdotool", "search", "--onlyvisible", "--name", title).splitlines(), f"window {title}")[-1]

    def activate(self, title):
        window = self.window(title)
        self.run("xdotool", "windowactivate", "--sync", window)
        return window

    def active_title(self):
        return self.run("xdotool", "getactivewindow", "getwindowname")

    def lock(self, value=True):
        self.session.stdin.write("lock\n" if value else "unlock\n")
        self.session.stdin.flush()

    def advance(self, seconds):
        """Move the steady clock of the chosen program forward."""
        now = struct.unpack("q", self.clock.read_bytes())[0]
        with self.clock.open("r+b") as file:
            file.write(struct.pack("q", now + int(seconds * 1000)))

    # Fcitx5 with the built add-on, and a host window of another program.
    def fcitx(self, without=()):
        profile = self.root / "config/fcitx5"
        profile.mkdir()
        (profile / "profile").write_text("[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=rimes\n\n"
                                         "[Groups/0/Items/0]\nName=rimes\n\n[GroupOrder]\n0=Default\n")
        for kind in ("addon", "inputmethod"):
            target = self.root / "data/fcitx5" / kind
            target.mkdir(parents=True)
            shutil.copyfile(self.build / "test-data" / kind / "rimes.conf", target / "rimes.conf")
        arch = self.run("dpkg-architecture", "-qDEB_HOST_MULTIARCH")
        self.env["FCITX_ADDON_DIRS"] = f"{self.build}:/usr/lib/{arch}/fcitx5"
        self.start("fcitx", "fcitx5", "--disable=" + ",".join(("wayland", "kimpanel", "notificationitem", *without)))
        wait(lambda: self.run("fcitx5-remote"), "Fcitx5", 30)

    def open(self, keys):
        """Press a shortcut of XSIME; again when it was refused, as just after the start."""
        def pressed():
            before = self.launcher()["lastAction"].get("request", 0)
            self.key(keys)
            try:
                return wait(lambda: (last := self.launcher()["lastAction"]).get("request", 0) > before and last,
                            "answer to " + keys, 1)["ok"]
            except AssertionError:
                return False
        wait(pressed, lambda: f"{keys} is refused: {self.launcher()['lastAction']}")

    def launcher(self):
        return json.loads(self.run(self.build / "runtime/rimes-launch", "--status"))

    def modules(self, *wanted):
        """Leave only these official modules on, through the program people have for it."""
        def request(value):
            return json.loads(self.run(self.build / "runtime/rimes-plugins", "--request", input=json.dumps(value)))

        for plugin in request({"op": "list"})["plugins"]:
            on = plugin["id"] in wanted
            if plugin["enabled"] != on:
                request({"op": "enable" if on else "disable", "id": plugin["id"], "grant": plugin["grant"]})

    def record(self, kind, title, content, **header):
        """An ordinary Capsule file as the program writes it. The last one is the newest."""
        folder = self.user / "capsule/entries"
        folder.mkdir(mode=0o700, parents=True, exist_ok=True)
        folder.parent.chmod(0o700)
        self.records = getattr(self, "records", 0) + 1
        identity = str(uuid.uuid4())
        header = {"id": identity, "title": title, "updated_at": f"2026-12-01T00:{self.records:02}:00Z", **header}
        path = folder / (identity + ".md")
        path.touch(mode=0o600)
        path.write_text(f"---\ncapsule: {kind}\nversion: 1\n"
                        + "".join(f"{key}: {json.dumps(value, ensure_ascii=False)}\n" for key, value in header.items())
                        + "---\n\n" + content)
        return path

    def configure(self, **values):
        """Settings as the settings window saves them: whole file, fresh revision."""
        self.run(self.build / "rimes-gateway", "--unblock-source", "http:nobody")  # creates the file
        path = self.user / "configuration/preferences.json"
        saved = json.loads(path.read_text())
        saved.update(values, revision=uuid.uuid4().hex)
        fresh = path.with_name(".live.json")
        fresh.touch(mode=0o600)
        fresh.write_text(json.dumps(saved, ensure_ascii=False))
        fresh.replace(path)

    def host(self):
        """An ordinary GTK program with one text field; returns what it holds."""
        state = self.root / "host.txt"
        self.start("host", self.build / "rimes-gtk-host", state, 240000)
        self.activate("^RIMES GTK host$")
        wait(lambda: self.run("fcitx5-remote", "-n") == "rimes", lambda: "input method of the host is " + self.run("fcitx5-remote", "-n"))
        wait(lambda: "] activate token=" in self.log("fcitx"), "XSIME active in the host")

        def text():
            return state.read_text().removesuffix("\n").split("\t", 1)[1]
        return text


def main(scenario, **options):
    """`python3 <test> <build folder> [shared Rime data]`"""
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("stopped"))
    with Desktop(*sys.argv[1:3], **options) as desktop:
        scenario(desktop)
