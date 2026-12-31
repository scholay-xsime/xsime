#!/usr/bin/env python3
"""Type through a live Fcitx5 beside the real Cinnamon session services.

Needs cinnamon-screensaver and cinnamon-settings-daemon. Run it in a container:
  dbus-run-session -- xvfb-run -a cinnamon_session.py BUILD_DIR SHARED_DIR
logind (and loginctl, which cinnamon-screensaver asks for the session) is a
stand-in on a private bus; everything else is the packaged program.
"""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import gi

gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

from dbus_client import Probe

SAVER = "org.cinnamon.ScreenSaver"
PROXY = "org.freedesktop.ScreenSaver"
LOGIN = "org.freedesktop.login1"
SESSION = "/org/freedesktop/login1/session/fixture"
LOGIN_XML = """<node>
 <interface name='org.freedesktop.login1.Manager'>
  <method name='GetSession'><arg type='s' direction='in'/><arg type='o' direction='out'/></method>
  <method name='GetSessionByPID'><arg type='u' direction='in'/><arg type='o' direction='out'/></method>
  <property name='PreparingForSleep' type='b' access='read'/>
 </interface>
 <interface name='org.freedesktop.login1.Session'>
  <signal name='Lock'/><signal name='Unlock'/>
  <property name='LockedHint' type='b' access='read'/>
  <property name='Active' type='b' access='read'/>
 </interface>
</node>"""


def require(value: bool, message: str) -> None:
    if not value:
        raise RuntimeError(message)


class Desktop:
    def __init__(self, build: Path, shared: Path, root: Path) -> None:
        self.build, self.shared, self.root = build, shared, root
        self.processes: list[subprocess.Popen[bytes]] = []
        self.log = root / "fcitx5.log"
        self.session = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        address = subprocess.run(
            ["dbus-daemon", "--session", "--fork", "--print-address=1", "--print-pid=1"],
            check=True, capture_output=True, text=True).stdout.split()
        self.system_pid = int(address[1])
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = address[0]
        self.system = Gio.DBusConnection.new_for_address_sync(
            address[0], Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT
            | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        manager, session = Gio.DBusNodeInfo.new_for_xml(LOGIN_XML).interfaces
        self.system.register_object("/org/freedesktop/login1", manager, self._login,
                                    lambda *_: GLib.Variant("b", False), None)
        self.system.register_object(SESSION, session, None,
                                    lambda *args: GLib.Variant("b", args[4] == "Active"), None)
        Gio.bus_own_name_on_connection(self.system, LOGIN, Gio.BusNameOwnerFlags.NONE, None, None)
        loginctl = root / "bin/loginctl"
        loginctl.parent.mkdir()
        loginctl.write_text("#!/bin/sh\necho fixture\n")
        loginctl.chmod(0o755)
        os.environ["PATH"] = f"{loginctl.parent}:{os.environ['PATH']}"

    @staticmethod
    def _login(*args) -> None:
        args[-1].return_value(GLib.Variant("(o)", (SESSION,)))

    def start(self, *command: str, log: str) -> subprocess.Popen[bytes]:
        with open(self.root / log, "ab") as output:
            process = subprocess.Popen(command, stdout=output, stderr=output)
        self.processes.append(process)
        return process

    def close(self) -> None:
        for process in reversed(self.processes):
            process.kill()
            process.wait()
        os.kill(self.system_pid, 15)

    def owned(self, name: str) -> bool:
        return self.session.call_sync(
            "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
            GLib.Variant("(s)", (name,)), None, Gio.DBusCallFlags.NONE, 2000, None).unpack()[0]

    def wait(self, ready, message: str, seconds: float = 20) -> None:
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            GLib.MainContext.default().iteration(False)
            if ready():
                return
            time.sleep(0.02)
        raise RuntimeError(message)

    def active(self) -> bool:
        if not self.owned(SAVER):
            return False
        return self.session.call_sync(SAVER, "/org/cinnamon/ScreenSaver", SAVER, "GetActive", None, None,
                                      Gio.DBusCallFlags.NO_AUTO_START, 5000, None).unpack()[0]

    def lock_from_logind(self) -> None:
        self.system.emit_signal(None, SESSION, "org.freedesktop.login1.Session", "Lock", None)
        self.system.flush_sync(None)

    def start_fcitx(self) -> None:
        config, data = self.root / "config/fcitx5", self.root / "data/fcitx5"
        config.mkdir(parents=True)
        (config / "profile").write_text(
            "[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=rimes\n\n"
            "[Groups/0/Items/0]\nName=rimes\n\n[GroupOrder]\n0=Default\n")
        for kind in ("addon", "inputmethod"):
            (data / kind).mkdir(parents=True)
            (data / kind / "rimes.conf").write_bytes(
                (self.build / "test-data" / kind / "rimes.conf").read_bytes())
        for name in ("user", "log", "home", "runtime"):
            (self.root / name).mkdir(mode=0o700)
        addons = next(Path("/usr/lib").glob("*/fcitx5"))
        os.environ.update({
            "HOME": str(self.root / "home"), "XDG_RUNTIME_DIR": str(self.root / "runtime"),
            "XDG_CONFIG_HOME": str(self.root / "config"), "XDG_DATA_HOME": str(self.root / "data"),
            "FCITX_ADDON_DIRS": f"{self.build}:{addons}", "RIMES_SHARED_DIR": str(self.shared),
            "RIMES_USER_DIR": str(self.root / "user"), "RIMES_LOG_DIR": str(self.root / "log"),
            "RIMES_BUFFER_HEADLESS": "1", "RIMES_CAPSULE_HEADLESS": "1",
        })
        self.start("fcitx5", "--disable=wayland,kimpanel,notificationitem", "--verbose=*=4", log="fcitx5.log")
        self.wait(lambda: "librime deploy finished" in self.log.read_text(errors="replace"),
                  "fcitx5 did not become ready", 150)


def typed(probe: Probe, ic: Gio.DBusProxy) -> bool:
    """True if nihao + Space committed 你好, False if every key went through."""
    probe.commits.clear()
    handled = []
    for key in (*"nihao", "space"):
        handled.append(probe.process(ic, key))
        probe.process(ic, key, True)
        probe.pump(0.03)
    probe.pump(0.4)
    require(all(handled) or not any(handled), f"a word was only partly handled: {handled}")
    require(any(handled) == ("你好" in probe.commits), f"unexpected commit {probe.commits}")
    return all(handled)


def run(desktop: Desktop, idle: bool) -> None:
    desktop.start("csd-screensaver-proxy", log="proxy.log")
    desktop.wait(lambda: desktop.owned(PROXY), "csd-screensaver-proxy did not start")
    try:
        desktop.session.call_sync(PROXY, "/org/freedesktop/ScreenSaver", PROXY, "GetActive", None, None,
                                  Gio.DBusCallFlags.NONE, 2000, None)
        print("note: this Cinnamon answers GetActive on the proxy")
    except GLib.Error as error:
        print("Cinnamon's proxy answers GetActive with", Gio.DBusError.get_remote_error(error))

    desktop.start_fcitx()
    probe = Probe()
    probe.wait_for_name()
    probe.controller().call_sync("SetCurrentIM", GLib.Variant("(s)", ("rimes",)),
                                 Gio.DBusCallFlags.NO_AUTO_START, 2000, None)
    _path, ic = probe.create_ic()
    probe.pump(0.5)
    require(typed(probe, ic), "Chinese cannot be typed beside csd-screensaver-proxy")
    print("ok: typing works in a Cinnamon session")

    screensaver = desktop.start("cinnamon-screensaver", log="screensaver.log")
    desktop.wait(lambda: desktop.owned(SAVER), "cinnamon-screensaver did not start")
    probe.pump(1)
    require(typed(probe, ic), "starting cinnamon-screensaver stopped typing")

    for name, lock in (
        ("the lock command", lambda: subprocess.run(["cinnamon-screensaver-command", "--lock"], timeout=30, check=False)),
        ("logind", desktop.lock_from_logind),
    ):
        lock()
        desktop.wait(desktop.active, f"cinnamon-screensaver did not lock through {name}")
        probe.pump(0.5)
        require(not typed(probe, ic), f"typing went on while locked through {name}")
        subprocess.run(["cinnamon-screensaver-command", "--deactivate"], timeout=30, check=False)
        desktop.wait(lambda: not desktop.active(), "cinnamon-screensaver did not unlock")
        probe.pump(0.5)
        require(typed(probe, ic), f"typing did not return after a lock through {name}")
        print(f"ok: typing stops and returns with a lock through {name}")

    if idle:
        # It leaves the bus by itself after 30 idle seconds.
        desktop.wait(lambda: not desktop.owned(SAVER), "cinnamon-screensaver did not leave when idle", 60)
        require(screensaver.wait(10) == 0, "cinnamon-screensaver failed")
        require(typed(probe, ic), "typing stopped when cinnamon-screensaver left the bus")
        print("ok: typing goes on after cinnamon-screensaver has left the bus")


def main() -> int:
    arguments = [value for value in sys.argv[1:] if value != "--skip-idle"]
    if len(arguments) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="xsime-cinnamon-") as directory:
        desktop = Desktop(Path(arguments[0]).resolve(), Path(arguments[1]).resolve(), Path(directory))
        try:
            run(desktop, "--skip-idle" not in sys.argv)
        except (RuntimeError, GLib.Error, subprocess.SubprocessError) as error:
            print(f"FAIL: {error}", file=sys.stderr)
            for path in sorted(Path(directory).glob("*.log")):
                print(f"---- {path.name}", *path.read_text(errors="replace").splitlines()[-25:], sep="\n", file=sys.stderr)
            return 1
        finally:
            desktop.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
