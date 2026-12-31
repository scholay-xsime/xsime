"""Owns the clipboard and prints every single request, that for the list of kinds too. Gives nothing."""
from Xlib import X, display
from Xlib.protocol import event

screen = display.Display()
window = screen.screen().root.create_window(0, 0, 1, 1, 0, X.CopyFromParent)
clipboard = screen.get_atom("CLIPBOARD")
window.set_selection_owner(clipboard, X.CurrentTime)
assert screen.get_selection_owner(clipboard) == window
print("ready", flush=True)
while True:
    asked = screen.next_event()
    if asked.type == X.SelectionRequest:
        print("request", screen.get_atom_name(asked.target), flush=True)
        asked.requestor.send_event(event.SelectionNotify(time=asked.time, requestor=asked.requestor, selection=asked.selection,
                                                         target=asked.target, property=X.NONE))
        screen.flush()
