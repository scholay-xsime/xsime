# 电音演奏 (`builtin.music`) on Linux

`rimes-music` is the Mac's music panel in a window of its own, because the Buffer window on Linux never takes the keyboard. The rules and the synthesizer are the shared C++ of the official plug-in (`OfficialPlugins/native/shared/music`).

- `core/music_keys`: hardware keycodes of X11 and Wayland to W3C key names, so the layout and the input method do not matter.
- `core/music_engine`: the session, its 3 ms clock and `rimes::audio::Output`. The clock has its own thread.
- `core/music_kit`: reads the AVL Black Pearl kit and compares it with the SHA-256 in its `provenance.json`.
- `ui/`: the window and the program.

The window handles key events before GTK gives them to a widget. Only the tempo field has an input method, so no input method sees the playing keys. Everything is silent when the window loses the focus, the screen locks, the plug-in is switched off or the window closes.

The kit is another work under CC BY-SA 3.0. It is installed unchanged in `share/rimes/music` with its readme and origin.

## Opening

`rimes-launch music`, or `WorkspaceLauncher::Open("music")` inside Fcitx. Both check that the plug-in is enabled.

## Checks

```sh
rimes-music --check-kit
xvfb-run -a rimes-music --render DIR     # pictures of invented states
ctest -R '^(music-|audio-)'
dbus-run-session -- xvfb-run -a python3 platforms/linux/music/tests/music_desktop_test.py BUILD_DIR STAGED_DATA
```

The last one sends real key events to the window beside Fcitx5 with 犀术IME on X11. Sound on a real device and Wayland need a desktop.
