"""A private X11 desktop in which a test presses the real buttons of the real programs.

Run under dbus-run-session (ime/tests/portal_fixture_bus.conf) and xvfb-run.
Widgets are found by the name a screen reader gets: GTK's own accessibility
bridge publishes them on the test bus, where a small registry stands in for
at-spi2-core. The mouse and the keyboard are X11 events from xdotool.
"""
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import subprocess
import sys
import threading
import time

import gi
from gi.repository import Gio, GLib

ROOT = "/org/a11y/atspi/accessible/root"
ACCESSIBLE = "org.a11y.atspi.Accessible"
REGISTRY = """<node>
<interface name='org.a11y.atspi.Socket'>
<method name='Embed'><arg type='(so)' direction='in'/><arg type='(so)' direction='out'/></method>
<method name='Unembed'><arg type='(so)' direction='in'/></method></interface>
<interface name='org.a11y.atspi.Registry'>
<method name='GetRegisteredEvents'><arg type='a(ss)' direction='out'/></method></interface>
<interface name='org.a11y.atspi.DeviceEventController'>
<method name='GetKeystrokeListeners'><arg type='a(souua(iisi)u(bbb))' direction='out'/></method>
<method name='GetDeviceEventListeners'><arg type='a(souua(iisi)u(bbb))' direction='out'/></method>
</interface></node>"""
SENSITIVE, SHOWING, CHECKED = 24, 25, 4
BUTTONS = ("push button", "toggle button", "switch", "check box", "radio button", "combo box", "link", "menu item")


class Failure(AssertionError):
    pass


class Node:
    """One widget as a screen reader sees it."""

    def __init__(self, desktop, owner, path):
        self.desktop, self.owner, self.path = desktop, owner, path

    def call(self, interface, method, arguments=None):
        return self.desktop.bus.call_sync(self.owner, self.path, interface, method, arguments, None,
                                          Gio.DBusCallFlags.NO_AUTO_START, 4000, None).unpack()

    def get(self, name, interface=ACCESSIBLE):
        return self.call("org.freedesktop.DBus.Properties", "Get", GLib.Variant("(ss)", (interface, name)))[0]

    @property
    def name(self):
        return self.get("Name")

    @property
    def role(self):
        return self.call(ACCESSIBLE, "GetRoleName")[0]

    def state(self, bit):
        words = self.call(ACCESSIBLE, "GetState")[0]
        return bool(words[bit // 32] >> bit % 32 & 1)

    @property
    def showing(self):
        return self.state(SHOWING)

    @property
    def box(self):
        return self.call("org.a11y.atspi.Component", "GetExtents", GLib.Variant("(u)", (0,)))[0]

    @property
    def value(self):
        return self.get("CurrentValue", "org.a11y.atspi.Value")

    def children(self):
        return [Node(self.desktop, *child) for child in self.call(ACCESSIBLE, "GetChildren")[0]]

    def walk(self, hidden=False):
        """This widget and all that are visible in it."""
        yield self
        for child in self.children():
            try:
                if hidden or child.showing:
                    yield from child.walk(hidden)
            except GLib.Error:
                continue  # rebuilt while we looked


def serve(address, name, xml, paths, called):
    """Answer a D-Bus service on a thread of its own, beside the test's own calls. Returns its connection."""
    ready, served = threading.Event(), []

    def run():
        context = GLib.MainContext()
        context.push_thread_default()
        bus = Gio.DBusConnection.new_for_address_sync(
            address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        node = Gio.DBusNodeInfo.new_for_xml(xml)
        for path, interface in paths:
            bus.register_object(path, node.lookup_interface(interface), called, None, None)
        served.append(bus)
        bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                      GLib.Variant("(su)", (name, 0)), None, Gio.DBusCallFlags.NONE, 4000, None)
        ready.set()
        GLib.MainLoop.new(context, False).run()

    threading.Thread(target=run, daemon=True).start()
    if not ready.wait(10):
        raise Failure(f"{name} did not start")
    return served[0]


class Registry:
    """Takes the programs' registrations in place of at-spi2-core."""

    def __init__(self, address):
        self.programs = []

        def called(bus, sender, _path, _interface, method, _arguments, reply):
            if method == "Embed":
                self.programs.append(sender)
                reply.return_value(GLib.Variant("((so))", ((bus.get_unique_name(), ROOT),)))
            elif method == "GetRegisteredEvents":
                reply.return_value(GLib.Variant("(a(ss))", ([],)))
            elif method == "Unembed":
                reply.return_value(None)
            else:
                reply.return_value(GLib.Variant("(a(souua(iisi)u(bbb)))", ([],)))

        serve(address, "org.a11y.atspi.Registry", REGISTRY, (
            (ROOT, "org.a11y.atspi.Socket"), ("/org/a11y/atspi/registry", "org.a11y.atspi.Registry"),
            ("/org/a11y/atspi/registry/deviceeventcontroller", "org.a11y.atspi.DeviceEventController")), called)


class ScreenSaver:
    """The desktop's screen saver, which says when the session is locked."""
    NAME, PATH = "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver"

    def __init__(self, address):
        self.locked = False
        self.bus = serve(address, self.NAME, f"""<node><interface name='{self.NAME}'>
            <method name='GetActive'><arg type='b' direction='out'/></method></interface></node>""",
                         ((self.PATH, self.NAME),),
                         lambda *call: call[-1].return_value(GLib.Variant("(b)", (self.locked,))))

    def lock(self, locked):
        self.locked = locked
        self.bus.emit_signal(None, self.PATH, self.NAME, "ActiveChanged", GLib.Variant("(b)", (locked,)))
        self.bus.flush_sync(None)


class Desktop:
    def __init__(self, build, root, output=None):
        if not os.environ.get("DISPLAY") or not os.environ.get("DBUS_SESSION_BUS_ADDRESS"):
            raise SystemExit("use a private display and bus")
        self.build, self.root, self.output = Path(build).resolve(), Path(root), output and Path(output)
        self.processes, self.logs = {}, []
        address = os.environ["DBUS_SESSION_BUS_ADDRESS"]
        folders = {name: self.root / folder for name, folder in {
            "HOME": "home", "XDG_RUNTIME_DIR": "runtime", "XDG_CONFIG_HOME": "config", "XDG_DATA_HOME": "data",
            "XDG_CACHE_HOME": "cache", "RIMES_USER_DIR": "user", "RIMES_LOG_DIR": "rime-log"}.items()}
        for folder in folders.values():
            folder.mkdir(mode=0o700)
        self.user = folders["RIMES_USER_DIR"]
        clean = {name: value for name, value in os.environ.items() if not name.startswith("RIMES_")}
        self.env = {**clean, **{name: str(folder) for name, folder in folders.items()},
                    "GTK_IM_MODULE": "gtk-im-context-simple", "LC_ALL": "C.UTF-8", "LANG": "C.UTF-8",
                    "AT_SPI_BUS_ADDRESS": address, "PATH": f"{self.build}:{self.build / 'runtime'}:{os.environ['PATH']}"}
        self.env.pop("NO_AT_BRIDGE", None)
        self.registry = Registry(address)
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)

    # Programs

    def start(self, name, *command, **env):
        log = (self.root / f"{name}.log").open("a")
        self.logs.append(log)
        process = subprocess.Popen([str(part) for part in command], env={**self.env, **env}, stdout=log, stderr=log)
        self.processes[name] = process
        return process

    def run(self, *command, text=None):
        return subprocess.run([str(part) for part in command], env=self.env, input=text, check=True, timeout=20,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True).stdout.strip()

    def log(self, name):
        return (self.root / f"{name}.log").read_text(errors="replace")

    def stop(self, name, how=signal.SIGTERM):
        process = self.processes.pop(name)
        if process.poll() is None:
            process.send_signal(how)
            try:
                process.wait(5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()

    def close(self):
        for name in reversed(list(self.processes)):
            self.stop(name)
        # What the launcher started belongs to nobody here.
        for pid in self.pids():
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        self.wait(lambda: not self.pids(), "a program of the test does not end")
        for log in self.logs:
            log.close()

    def wait(self, check, detail, seconds=12):
        """Wait for a condition. A widget that goes away while we look is looked for again."""
        until, seen = time.monotonic() + seconds, None
        while True:
            try:
                seen = check()
                if seen:
                    return seen
            except (GLib.Error, OSError, ValueError, subprocess.CalledProcessError) as error:
                seen = error
            if time.monotonic() > until:
                raise Failure(f"{detail() if callable(detail) else detail} (last: {seen!r})")
            time.sleep(0.03)

    def never(self, check, seconds, detail):
        """Nothing happens: the one case in which a test has to let time pass."""
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            if check():
                raise Failure(detail)
            time.sleep(0.05)

    def pids(self, program=None):
        """Running processes of this desktop, or of one of its programs."""
        found = []
        for entry in Path("/proc").iterdir():
            try:
                if entry.name.isdigit() and program in (None, Path(os.readlink(entry / "exe")).name) and \
                        str(self.root).encode() in (entry / "environ").read_bytes():
                    found.append(int(entry.name))
            except OSError:
                pass
        return found

    # Windows, mouse and keyboard

    def window_manager(self):
        manager = self.start("window-manager", "xfwm4", "--compositor=off")

        def ready():
            if manager.poll() is not None:
                raise Failure("the window manager ended")
            return "window id # 0x" in self.run("xprop", "-root", "_NET_SUPPORTING_WM_CHECK")
        self.wait(ready, "no window manager")
        # The first window shown while xfwm4 is still starting may never become active.
        subprocess.run([sys.executable, "-c", PROBE], env={**self.env, "NO_AT_BRIDGE": "1"}, check=True, timeout=30)

    def windows(self, title):
        found = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", title], env=self.env,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, timeout=10)
        return found.stdout.split()

    def window(self, title, seconds=12):
        return self.wait(lambda: self.windows(title), f"no window {title}", seconds)[-1]

    def activate(self, window):
        self.run("xdotool", "windowactivate", "--sync", window)

    def focus(self):
        """The window which gets the keys, and the one which the window manager marks."""
        return self.run("xdotool", "getwindowfocus"), self.run("xdotool", "getactivewindow")

    def frame(self, window):
        lines = self.run("xdotool", "getwindowgeometry", "--shell", window).splitlines()
        values = dict(line.split("=", 1) for line in lines if "=" in line)
        return tuple(int(values[name]) for name in ("X", "Y", "WIDTH", "HEIGHT"))

    def key(self, *keys):
        self.run("xdotool", "key", "--delay", "30", *keys)

    def type(self, text):
        self.run("xdotool", "type", "--delay", "40", text)

    def point(self, x, y, *action):
        self.run("xdotool", "mousemove", x, y, *action)

    # Widgets

    def programs(self):
        alive = []
        for owner in list(self.registry.programs):
            try:
                node = Node(self, owner, ROOT)
                alive.append((self.bus.call_sync(
                    "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                    GLib.Variant("(s)", (owner,)), None, Gio.DBusCallFlags.NONE, 4000, None).unpack()[0], node))
            except GLib.Error:
                continue
        return alive

    def widgets(self, program, hidden=False):
        pids = self.pids(program)
        for pid, root in self.programs():
            if pid in pids:
                for window in root.children():
                    try:
                        yield from window.walk(hidden)
                    except GLib.Error:
                        continue

    def look(self, program, name=None, role=None):
        found = []
        for node in self.widgets(program):
            try:
                if (name is None or node.name == name) and (role is None or node.role in (role if isinstance(role, tuple) else (role,))):
                    found.append(node)
            except GLib.Error:
                continue
        return found

    def widget(self, program, name, role=BUTTONS, seconds=12):
        return self.wait(lambda: self.look(program, name, role), lambda: f"{program} shows no {name}: {self.texts(program)}", seconds)[0]

    def unnamed(self, program):
        """Buttons for which a screen reader has no word, also those out of sight just now."""
        nameless = []
        for node in self.widgets(program, hidden=True):
            try:
                if node.role in BUTTONS and not node.name.strip():
                    nameless.append((node.role, node.path, node.box))
            except GLib.Error:
                continue
        return nameless

    def texts(self, program):
        """Every name on the screen of a program, in reading order."""
        found = []
        for node in self.widgets(program):
            try:
                if node.name:
                    found.append(node.name)
            except GLib.Error:
                continue
        return found

    def shows(self, program, text, seconds=12):
        self.wait(lambda: text in self.texts(program), lambda: f"{program} does not show {text}: {self.texts(program)}", seconds)

    def click(self, program, name, role=BUTTONS, seconds=12):
        """One press of the left mouse button in the middle of the widget, once it can be used and stands still."""
        seen = {}

        def ready():
            node = seen.pop("node", None) or next(iter(self.look(program, name, role)), None)
            if not node:
                return None
            box, showing, usable = node.box, node.showing, node.state(SENSITIVE)
            if box == seen.get("box") and box[2] > 1 and box[3] > 1 and showing and usable:
                return node
            seen.update(box=box, why=f"at {box}, {'on the screen' if showing else 'hidden'}, {'usable' if usable else 'gray'}")
            # One that was drawn anew leaves a dead widget behind, which answers and is never usable.
            if showing and usable:
                seen["node"] = node
            return None
        node = self.wait(ready, lambda: f"{program}: {name} cannot be pressed ({seen.get('why', 'not there')}): {self.texts(program)}", seconds)
        x, y, width, height = seen["box"]
        self.point(x + width // 2, y + height // 2, "click", 1)
        return node

    def picture(self, name):
        if not self.output:
            return
        self.output.mkdir(parents=True, exist_ok=True)
        subprocess.run([sys.executable, "-c", PICTURE, str(self.output / f"{name}.png")], env={**self.env, "NO_AT_BRIDGE": "1"}, check=False, timeout=20)

    def shades(self, box):
        """The darkest and the lightest gray on the screen inside a widget."""
        return tuple(int(shade) for shade in subprocess.run(
            [sys.executable, "-c", SHADES, *map(str, box)], env={**self.env, "NO_AT_BRIDGE": "1"}, check=True, timeout=20,
            stdout=subprocess.PIPE, text=True).stdout.split())

    # XSIME

    def installed(self, identity):
        return next(row for row in json.loads(self.run("rimes-plugins", "--list"))["plugins"] if row["id"] == identity)

    def plugin(self, identity, on=True):
        """Switch a plug-in on or off as the settings window does; a package that is not bundled comes from the build."""
        if not self.installed(identity)["installed"]:
            self.run(self.build / "music/rimes-music-desktop-probe", "--install", self.user, identity)
        answer = subprocess.run(["rimes-plugins", "--request"], env=self.env, stdout=subprocess.PIPE, text=True, timeout=20, input=json.dumps(
            {"op": "enable" if on else "disable", "id": identity, "grant": self.installed(identity)["grant"]})).stdout
        if not json.loads(answer).get("ok"):
            raise Failure(f"{identity} was refused: {answer}")

    def preferences(self):
        return json.loads((self.user / "configuration/preferences.json").read_text())

    def change(self, **values):
        """What the settings window would save. Only for the state a test starts from."""
        saved = {**self.preferences(), **values, "revision": secrets.token_hex(16)}
        target = self.user / "configuration/preferences.json"
        fresh = target.with_name(".test-preferences")
        fresh.write_text(json.dumps(saved, ensure_ascii=False))
        fresh.chmod(0o600)
        fresh.replace(target)
        return saved

    def fcitx(self, shared, methods=("rimes", "keyboard-us")):
        config = self.root / "config/fcitx5"
        config.mkdir(exist_ok=True)
        items = "\n\n".join(f"[Groups/0/Items/{index}]\nName={name}" for index, name in enumerate(methods))
        (config / "profile").write_text(f"[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM={methods[0]}\n\n{items}\n\n[GroupOrder]\n0=Default\n")
        for kind in ("addon", "inputmethod"):
            (self.root / "data/fcitx5" / kind).mkdir(parents=True, exist_ok=True)
            shutil.copyfile(self.build / "test-data" / kind / "rimes.conf", self.root / "data/fcitx5" / kind / "rimes.conf")
        modules = next(Path("/usr/lib").glob("*/fcitx5"))
        self.env.update(FCITX_ADDON_DIRS=f"{self.build}:{modules}", RIMES_SHARED_DIR=str(shared),
                        RIMES_BUFFER_UI=str(self.build / "rimes-buffer"), RIMES_CAPSULE_UI=str(self.build / "rimes-capsule"))
        self.start("fcitx5", "fcitx5", "--disable=wayland,kimpanel,notificationitem", "--verbose=rimes=5,rimes.buffer=5")
        # The first deployment of a new user takes a while.
        self.wait(lambda: "librime deploy finished" in self.log("fcitx5") and self.run("fcitx5-remote"), "Fcitx5 is not ready", 150)


PROBE = """
import sys, time, gi
gi.require_version('Gtk', '3.0')
gi.require_version('GdkX11', '3.0')
from gi.repository import Gtk, GdkX11
window = Gtk.Window(title='xsime-wm-probe')
window.show()
until, shown = time.monotonic() + 15, 0
while time.monotonic() < until:
    while Gtk.events_pending():
        Gtk.main_iteration_do(False)
    if window.is_active():
        sys.exit(0)
    if time.monotonic() - shown > 1:
        window.present_with_time(GdkX11.x11_get_server_time(window.get_window()))
        shown = time.monotonic()
    time.sleep(.02)
sys.exit('the window manager never activated a window')
"""
PICTURE = """
import sys, gi
gi.require_version('Gdk', '3.0')
from gi.repository import Gdk
root = Gdk.get_default_root_window()
Gdk.pixbuf_get_from_window(root, 0, 0, root.get_width(), root.get_height()).savev(sys.argv[1], 'png', [], [])
"""
SHADES = """
import sys, gi
gi.require_version('Gdk', '3.0')
from gi.repository import Gdk
x, y, width, height = map(int, sys.argv[1:])
image = Gdk.pixbuf_get_from_window(Gdk.get_default_root_window(), x, y, width, height)
data, row, size = image.get_pixels(), image.get_rowstride(), image.get_n_channels()
gray = [sum(data[row * line + size * column + part] for part in range(3)) // 3 for line in range(height) for column in range(width)]
print(min(gray), max(gray))
"""
