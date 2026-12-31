"""Wait until a private window manager really gives a window the focus.

_NET_SUPPORTED appears before xfwm4 has finished starting, and a window
presented in that gap may never become active. Wait until the window manager
activates a throwaway window before the test opens its own.
"""
import sys, time
import gi
gi.require_version('Gtk', '3.0')
gi.require_version('GdkX11', '3.0')
from gi.repository import Gtk, GdkX11
window = Gtk.Window(title='xsime-wm-probe')
window.set_default_size(64, 64)
window.show()
until, presented = time.monotonic() + 15, 0.0
while time.monotonic() < until:
    while Gtk.events_pending():
        Gtk.main_iteration_do(False)
    if window.is_active():
        sys.exit(0)
    if time.monotonic() - presented > 1:
        window.present_with_time(GdkX11.x11_get_server_time(window.get_window()))
        presented = time.monotonic()
    time.sleep(.02)
sys.exit('private window manager never activated a window')
