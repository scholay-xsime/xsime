"""login1 and the screen saver of a private test bus. Lines on stdin: lock, unlock."""
import sys

import gi

gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

LOGIN = "org.freedesktop.login1"
SESSION = "/org/freedesktop/login1/session/fixture"
SAVER = "/org/freedesktop/ScreenSaver"
XML = """<node>
<interface name="org.freedesktop.login1.Manager">
 <property name="PreparingForSleep" type="b" access="read"/>
 <method name="GetSessionByPID"><arg type="u" direction="in"/><arg type="o" direction="out"/></method>
 <method name="GetSession"><arg type="s" direction="in"/><arg type="o" direction="out"/></method>
</interface>
<interface name="org.freedesktop.login1.Session">
 <property name="LockedHint" type="b" access="read"/>
 <property name="Active" type="b" access="read"/>
</interface>
<interface name="org.freedesktop.ScreenSaver"><method name="GetActive"><arg type="b" direction="out"/></method></interface>
</node>"""

bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
loop = GLib.MainLoop()
locked = False


def call(_bus, _sender, _path, _interface, name, _args, invocation):
    invocation.return_value(GLib.Variant("(b)", (locked,)) if name == "GetActive" else GLib.Variant("(o)", (SESSION,)))


def read(_bus, _sender, _path, _interface, name):
    return GLib.Variant("b", {"LockedHint": locked, "Active": True}.get(name, False))


manager, session, saver = Gio.DBusNodeInfo.new_for_xml(XML).interfaces
bus.register_object("/org/freedesktop/login1", manager, call, read, None)
bus.register_object(SESSION, session, call, read, None)
bus.register_object(SAVER, saver, call, read, None)
for name in (LOGIN, "org.freedesktop.ScreenSaver"):
    bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                  GLib.Variant("(su)", (name, 0)), None, 0, -1, None)


def command(channel, _condition):
    global locked
    line = channel.readline()
    if not line:
        loop.quit()
        return False
    locked = line.strip() == "lock"
    bus.emit_signal(None, SESSION, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                    GLib.Variant("(sa{sv}as)", (LOGIN + ".Session", {"LockedHint": GLib.Variant("b", locked)}, [])))
    bus.emit_signal(None, SAVER, "org.freedesktop.ScreenSaver", "ActiveChanged", GLib.Variant("(b)", (locked,)))
    return True


GLib.io_add_watch(sys.stdin, GLib.IO_IN | GLib.IO_HUP, command)
print("ready", flush=True)
loop.run()
