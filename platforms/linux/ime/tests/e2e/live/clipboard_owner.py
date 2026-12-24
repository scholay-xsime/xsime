"""An ordinary program that owns the clipboard: <its name> text|image|file <value>.

Prints one line for every request it gets, so a test can count them.
"""
import sys

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GLib, Gtk

name, kind, value = sys.argv[1:]
GLib.set_prgname(name)
Gtk.init(None)
types = {"text": ["UTF8_STRING", "text/plain;charset=utf-8"], "image": ["image/png"],
         "file": ["text/uri-list", "x-special/gnome-copied-files", "UTF8_STRING"]}[kind]


def give(_widget, data, info, _time):
    print("request", types[info], flush=True)
    if kind == "image":
        content = open(value, "rb").read()
    elif types[info] == "text/uri-list":
        content = (GLib.filename_to_uri(value) + "\r\n").encode()
    elif types[info] == "x-special/gnome-copied-files":
        content = ("copy\n" + GLib.filename_to_uri(value)).encode()
    else:
        content = value.encode()
    data.set(data.get_target(), 8, content)


window = Gtk.Window(title=name, accept_focus=False, focus_on_map=False, decorated=False, default_width=8, default_height=8)
window.move(1270, 890)  # not over the window under test
window.show_all()
# As GTK's own clipboard does it: an invisible window owns the selection.
owner = Gtk.Invisible()
owner.realize()
for index, target in enumerate(types):
    Gtk.selection_add_target(owner, Gdk.SELECTION_CLIPBOARD, Gdk.Atom.intern(target, False), index)
owner.connect("selection-get", give)
assert Gtk.selection_owner_set(owner, Gdk.SELECTION_CLIPBOARD, Gdk.CURRENT_TIME)
Gdk.flush()
print("ready", flush=True)
Gtk.main()
