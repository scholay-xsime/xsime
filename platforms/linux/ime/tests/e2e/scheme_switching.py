#!/usr/bin/env python3
"""Type 你好 with each named Fcitx5 input method in turn, in one live process.

Usage: scheme_switching.py rimes rime pinyin ...
Every method is used twice, so that each is also left and entered again.
"""
import sys
import time

from gi.repository import Gio, GLib

from dbus_client import Probe


def call(probe, method, arguments=None):
    return probe.controller().call_sync(method, arguments, Gio.DBusCallFlags.NO_AUTO_START, 30000, None)


def type_hello(probe, context, name):
    # An engine that is still deploying takes no keys yet: try again for a while.
    deadline = time.monotonic() + 60
    while True:
        call(probe, "SetCurrentIM", GLib.Variant("(s)", (name,)))
        probe.pump(0.2)
        current = call(probe, "CurrentInputMethod").unpack()[0]
        assert current == name, f"asked for {name}, Fcitx5 uses {current!r}"
        probe.commits.clear()
        probe.type_text(context, "nihao")
        probe.pump(0.3)
        probe.process(context, "space")
        probe.process(context, "space", True)
        probe.pump(0.3)
        if probe.commits == ["你好"]:
            print(f"ok: {name} typed 你好")
            return
        assert time.monotonic() < deadline, f"{name} typed {probe.commits!r}"
        probe.process(context, "Escape")
        probe.process(context, "Escape", True)
        time.sleep(1)


def main():
    names = sys.argv[1:]
    probe = Probe()
    probe.wait_for_name()
    _path, context = probe.create_ic()
    for name in names + names:
        type_hello(probe, context, name)


if __name__ == "__main__":
    main()
