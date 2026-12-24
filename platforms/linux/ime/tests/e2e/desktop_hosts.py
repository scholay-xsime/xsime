#!/usr/bin/env python3
"""Native GTK/Qt, Firefox, Electron and terminal input on a private display/bus.

Run under dbus-run-session with ime/tests/portal_fixture_bus.conf, with xvfb-run
for X11, or with --wayland for a headless sway of its own (needs sway and wtype).
The bus must not auto-activate desktop portals in the temporary runtime folder.
No clipboard/paste injection is used.
Firefox and Electron are optional and use empty temporary profiles. Missing or failed hosts
are recorded explicitly; a selected host failure makes this command fail.
"""
import argparse
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


def tested():
    """What the results belong to: the source commit, the system and its Fcitx5."""
    here = Path(__file__).resolve().parent
    commit = os.environ.get("GITHUB_SHA") or subprocess.run(["git", "-C", here, "rev-parse", "HEAD"], text=True, capture_output=True).stdout.strip()
    release = dict(line.split("=", 1) for line in Path("/etc/os-release").read_text().splitlines() if "=" in line)
    packages = subprocess.run(["dpkg-query", "-W", "-f", "${Package} ${Version}\n", "fcitx5", "xfwm4", "sway"], text=True, capture_output=True).stdout
    return dict(sourceCommit=commit or None, testedAt=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), system=release["PRETTY_NAME"].strip('"'),
                packages=dict(line.split(" ", 1) for line in packages.splitlines() if not line.endswith(" ")))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("shared", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--firefox", type=Path)
    parser.add_argument("--electron", type=Path)
    parser.add_argument("--wayland", action="store_true")
    args = parser.parse_args()
    build, shared, output = [p.resolve() for p in (args.build, args.shared, args.output)]
    output.mkdir(parents=True, exist_ok=True)
    wayland = args.wayland
    assert (wayland or os.environ.get("DISPLAY")) and os.environ.get("DBUS_SESSION_BUS_ADDRESS"), "use a private display/bus"
    rows, processes, logs = [], [], []
    with tempfile.TemporaryDirectory(prefix="xsime-desktop-hosts-") as directory:
        root = Path(directory)
        env = dict(os.environ, XDG_RUNTIME_DIR=str(root / "runtime"),
                   XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
                   XDG_CACHE_HOME=str(root / "cache"), RIMES_USER_DIR=str(root / "user"),
                   RIMES_SHARED_DIR=str(shared), RIMES_LOG_DIR=str(root / "rime-logs"),
                   GTK_IM_MODULE="fcitx", QT_IM_MODULE="fcitx", XMODIFIERS="@im=fcitx",
                   RIMES_BUFFER_HEADLESS="1", RIMES_CAPSULE_HEADLESS="1",
                   RIMES_BUFFER_AUTO_CAPTURE="0", NO_AT_BRIDGE="1", LC_ALL="C.UTF-8",
                   PATH=str(build) + os.pathsep + os.environ["PATH"])
        if wayland:
            for name in ("DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY"):
                env.pop(name, None)
            env.update(WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_LIBINPUT_NO_DEVICES="1", XDG_SESSION_TYPE="wayland",
                       SWAYSOCK=str(root / "runtime/sway.sock"), GDK_BACKEND="wayland", QT_QPA_PLATFORM="wayland",
                       MOZ_ENABLE_WAYLAND="1", LIBGL_ALWAYS_SOFTWARE="1")
        for name in ("XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "RIMES_LOG_DIR"):
            Path(env[name]).mkdir(mode=0o700, parents=True)
        config = root / "config/fcitx5"
        config.mkdir()
        (config / "profile").write_text("[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=rimes\n\n[Groups/0/Items/0]\nName=rimes\n\n[GroupOrder]\n0=Default\n")
        for kind in ("addon", "inputmethod"):
            target = root / "data/fcitx5" / kind
            target.mkdir(parents=True)
            shutil.copyfile(build / "test-data" / kind / "rimes.conf", target / "rimes.conf")

        def run(*command):
            return subprocess.check_output([str(x) for x in command], env=env, text=True, stderr=subprocess.STDOUT).strip()

        arch = run("dpkg-architecture", "-qDEB_HOST_MULTIARCH")
        env["FCITX_ADDON_DIRS"] = f"{build}:/usr/lib/{arch}/fcitx5"

        def start(name, *command):
            log = (output / (name + ".log")).open("w")
            logs.append(log)
            process = subprocess.Popen([str(x) for x in command], env=env, stdout=log, stderr=log)
            processes.append(process)
            return process

        def stop(process):
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
            processes.remove(process)

        def wait(check, detail, seconds=20):
            deadline = time.monotonic() + seconds
            last = None
            while time.monotonic() < deadline:
                try:
                    value = check()
                    if value:
                        return value
                except (FileNotFoundError, json.JSONDecodeError, subprocess.CalledProcessError) as error:
                    last = str(error)
                time.sleep(0.05)
            raise AssertionError(f"{detail}; last={last}")

        def activations():
            return (output / "fcitx.log").read_text().count("] activate token=")

        def windows():
            found, nodes = [], [json.loads(run("swaymsg", "-r", "-t", "get_tree"))]
            while nodes:
                node = nodes.pop()
                nodes += node["nodes"] + node["floating_nodes"]
                if node.get("pid"):
                    found.append(node)
            return found

        def find_window(title):
            if not wayland:
                return run("xdotool", "search", "--onlyvisible", "--name", title).splitlines()[-1]
            return next((node["id"] for node in windows() if re.search(title, node["name"] or "")), None)

        def window_name(window):
            if not wayland:
                return run("xdotool", "getwindowname", window)
            return next(node["name"] for node in windows() if node["id"] == window)

        def send(*steps, wait=True):
            """Keys ("alt+shift+b"), ("text", ...) and pauses in seconds, in one go.

            Every wtype run is a new keyboard, which takes the focus from the
            window for a moment and so ends a composition or a Buffer capture.
            The pause lets the compositor hand that keyboard to the input method.
            """
            command = ["wtype", "-d", "80", "-s", "300"]
            for step in steps:
                if isinstance(step, tuple):
                    if wayland:
                        command.append(step[1])
                    else:
                        run("xdotool", "type", "--clearmodifiers", "--delay", 80, step[1])
                elif isinstance(step, float):
                    if wayland:
                        command += ["-s", str(int(step * 1000))]
                    else:
                        time.sleep(step)
                elif wayland:
                    *held, key = step.split("+")
                    command += [x for name in held for x in ("-M", name)] + ["-k", key] + [x for name in held for x in ("-m", name)]
                else:
                    run("xdotool", "key", step)
            if wayland:
                if not wait:
                    return subprocess.Popen(command, env=env)
                run(*command)

        chinese = (("text", "nihaox"), "BackSpace", "space")

        def buffer_round(read, before):
            """你好 through Buffer; the host must not see it before Return."""
            # Firefox lets go of the focus for a moment around Alt+Shift.
            steps = ("alt+shift+b", 0.7, *chinese)
            if wayland:
                typing = send(*steps, 2.0, "Return", wait=False)
                time.sleep(2.9)
            else:
                send(*steps, 0.15)
            seen = read()
            assert seen in before, seen
            if wayland:
                assert typing.wait(10) == 0
            else:
                send("Return")

        def focus(title, previous_activations, browser=False):
            window = wait(lambda: find_window(title), f"window {title}", 40)
            if wayland:
                run("swaymsg", f"[con_id={window}] focus")
            else:
                run("xdotool", "windowactivate", "--sync", window)
            if browser and not wayland:
                # Kiosk mode gives this public page a stable viewport without
                # depending on browser chrome, first-run prompts or URL focus.
                run("xdotool", "mousemove", "--window", window, 100, 100, "click", 1)
            wait(lambda: run("fcitx5-remote", "-o") == "", "fcitx5-remote")
            wait(lambda: "librime deploy finished" in (output / "fcitx.log").read_text(), "Rime deployment", 150)
            # A mapped Qt window can precede its asynchronous IM module/IC.
            # Wait for this new host's real activation, not just X window focus.
            try:
                wait(lambda: activations() > previous_activations, "native host Fcitx activation")
            except AssertionError:
                if browser and wayland:
                    run("grim", output / "browser-failure.png")
                elif browser:
                    print("browser window:", run("xdotool", "getwindowname", window), flush=True)
                    print("active window:", run("xdotool", "getactivewindow"), flush=True)
                    import gi
                    gi.require_version("Gdk", "3.0")
                    from gi.repository import Gdk
                    screen = Gdk.get_default_root_window()
                    Gdk.pixbuf_get_from_window(screen, 0, 0, screen.get_width(), screen.get_height()).savev(str(output / "browser-failure.png"), "png", [], [])
                raise
            return window

        def native_host(name, binary, title):
            state = root / (name + ".txt")
            previous_activations = activations()
            process = start(name, binary, state, 240000)
            try:
                focus(title, previous_activations)
                send(*chinese)
                wait(lambda: state.read_text().strip() == "commit\t你好", f"{name} native commit")
                if name.startswith("gtk3"):
                    assert any(line.startswith("preedit\t") and len(line) > len("preedit\t")
                               for line in state.with_suffix(".txt.events").read_text().splitlines()), "GTK did not expose preedit"
                # A second native commit must pass through Buffer's capture and
                # Return delivery, without leaking the staged text to the host.
                buffer_round(lambda: state.read_text().strip(), ("commit\t你好", "preedit"))
                wait(lambda: state.read_text().strip() == "commit\t你好你好", f"{name} Buffer commit")
                rows.append(dict(host=name, status="passed", checks=["preedit/backspace/native commit", "Buffer capture/Return delivery"], text=state.read_text().strip()))
            finally:
                if state.exists():
                    shutil.copyfile(state, output / (name + "-state.txt"))
                if state.with_suffix(".txt.events").exists():
                    shutil.copyfile(state.with_suffix(".txt.events"), output / (name + "-events.txt"))
                stop(process)

        try:
            if wayland:
                (root / "sway.conf").write_text("output HEADLESS-1 resolution 1280x800\nxwayland disable\n")
                start("window-manager", "sway", "-c", root / "sway.conf")
                env["WAYLAND_DISPLAY"] = wait(lambda: next((p.name for p in (root / "runtime").glob("wayland-*") if p.suffix != ".lock"), None), "sway")
                wait(lambda: run("swaymsg", "-t", "get_version"), "sway IPC")
                run("dbus-update-activation-environment", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME")
            else:
                run("dbus-update-activation-environment", "DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME")
                start("window-manager", "xfwm4", "--compositor=off")
                wait(lambda: "window id # 0x" in run("xprop", "-root", "_NET_SUPPORTING_WM_CHECK"), "X11 window manager")
            assert "false" in run("gdbus", "call", "--session", "--dest", "org.freedesktop.DBus", "--object-path", "/org/freedesktop/DBus", "--method", "org.freedesktop.DBus.NameHasOwner", "org.fcitx.Fcitx5"), "bus already owns Fcitx"
            start("fcitx", "fcitx5", "--disable=" + ("" if wayland else "wayland,") + "kimpanel,notificationitem")
            wait(lambda: "true" in run("gdbus", "call", "--session", "--dest", "org.freedesktop.DBus", "--object-path", "/org/freedesktop/DBus", "--method", "org.freedesktop.DBus.NameHasOwner", "org.fcitx.Fcitx5"), "Fcitx readiness")
            native_host("gtk3", build / "rimes-gtk-host", "^RIMES GTK host$")
            native_host("qt5", build / "rimes-qt-host", "^RIMES Qt host$")
            if wayland:
                # Without an IM module the compositor passes the text (text-input-v3).
                env["GTK_IM_MODULE"] = "wayland"
                native_host("gtk3-text-input", build / "rimes-gtk-host", "^RIMES GTK host$")
            for script in ("dbus_client.py", "dbus_buffer_client.py", "dbus_capsule_client.py"):
                observation = run("python3", Path(__file__).with_name(script))
                (output / (script + ".log")).write_text(observation + "\n")
            rows.append(dict(host="fcitx-dbus", status="passed", checks=["ordinary composition/Escape", "Buffer native delivery", "Capsule seed loading/native delivery"]))

            # The terminal child reads stdin; success comes from the actual XIM
            # commit received by the PTY, not from terminal screen OCR.
            terminal_state = root / "terminal.txt"
            terminal_probe = root / "terminal.py"
            terminal_probe.write_text("import pathlib,sys,time\nvalue=input()\npathlib.Path(sys.argv[1]).write_text(value)\ntime.sleep(30)\n")
            previous_activations = activations()
            terminal_name = "foot" if wayland else "xterm"
            options = ["--title=XSIME terminal"] if wayland else ["-u8", "-title", "XSIME terminal", "-e"]
            terminal = start(terminal_name, terminal_name, *options, "python3", terminal_probe, terminal_state)
            try:
                focus("^XSIME terminal$", previous_activations)
                send(*chinese, "Return")
                wait(lambda: terminal_state.read_text() == "你好", f"{terminal_name} -> PTY commit")
                rows.append(dict(host=terminal_name, status="passed", checks=[("text-input-v3" if wayland else "XIM") + " native commit into PTY"], text=terminal_state.read_text(),
                                 version=run(terminal_name, "--version" if wayland else "-version")))
            finally:
                stop(terminal)

            page = root / "browser.html"
            page.write_text('''<!doctype html><meta charset="utf-8"><title>XSIME Browser Probe</title>
<style>textarea{position:absolute;left:40px;top:40px;width:500px;height:180px}input{position:absolute;left:40px;top:260px}</style>
<textarea id="text" autofocus></textarea><input id="secret" type="password" autocomplete="off">
<script>
let composing=false; const text=document.getElementById('text'), secret=document.getElementById('secret');
function record(){document.title='XSIME Browser Probe|'+JSON.stringify({text:text.value,secret:secret.value,composing,active:document.activeElement.id});}
document.addEventListener('input',record);document.addEventListener('compositionstart',()=>{composing=true;record()});
document.addEventListener('compositionend',()=>{composing=false;record()});document.addEventListener('focusin',record);record();
</script>''')

            def browser_host(name, version, *command):
                previous_activations = activations()
                browser = start(name, *command)
                try:
                    window = focus("^XSIME Browser Probe", previous_activations, browser=True)

                    def browser_state():
                        return json.JSONDecoder().raw_decode(window_name(window).split("|", 1)[1])[0]

                    send(*chinese)
                    wait(lambda: browser_state()["text"] == "你好" and not browser_state()["composing"], f"{name} DOM native commit")
                    buffer_round(lambda: browser_state()["text"], ("你好",))
                    wait(lambda: browser_state()["text"] == "你好你好", f"{name} Buffer DOM commit")
                    send("Tab", 0.2, "alt+shift+b", 0.2, ("text", "public123"))
                    wait(lambda: browser_state()["secret"] == "public123", f"{name} disabled-IME password bypass")
                    assert browser_state()["text"] == "你好你好", browser_state()
                    (output / (name + "-dom.json")).write_text(json.dumps(browser_state(), ensure_ascii=False, indent=2) + "\n")
                    rows.append(dict(host=name, status="passed", checks=["DOM native commit", "Buffer capture/Return DOM delivery", "password disabled-IME bypass after Buffer shortcut"], version=version))
                finally:
                    stop(browser)

            if args.firefox:
                profile = root / "firefox-profile"
                profile.mkdir()
                (profile / "user.js").write_text('user_pref("browser.shell.checkDefaultBrowser", false);\nuser_pref("browser.startup.homepage_override.mstone", "ignore");\nuser_pref("datareporting.policy.dataSubmissionEnabled", false);\nuser_pref("toolkit.telemetry.enabled", false);\nuser_pref("termsofuse.bypassNotification", true);\nuser_pref("datareporting.policy.dataSubmissionPolicyBypassNotification", true);\nuser_pref("browser.aboutwelcome.enabled", false);\n')
                firefox = args.firefox.resolve()
                version = next(line for line in run(firefox, "--version").splitlines() if line.startswith("Mozilla Firefox "))
                browser_host("firefox", version, firefox, "--no-remote", "--new-instance", "--kiosk", "--profile", profile, page.as_uri())
            else:
                rows.append(dict(host="firefox", status="not_run", reason="supply --firefox /path/to/firefox"))
            if args.electron:
                app = root / "electron-app"
                app.mkdir()
                (app / "package.json").write_text('{"name":"xsime-probe","version":"1.0.0","main":"main.js"}')
                (app / "main.js").write_text("const {app,BrowserWindow}=require('electron');app.whenReady().then(()=>new BrowserWindow({width:640,height:480}).loadURL(process.argv.at(-1)))\n")
                electron = args.electron.resolve()
                # A container has no user namespaces for Chromium's own sandbox;
                # the page is the public one above.
                browser_host("electron", (electron.parent / "version").read_text().strip(), electron, "--no-sandbox", "--disable-gpu",
                             f"--user-data-dir={root / 'electron-profile'}", "--ozone-platform=" + ("wayland" if wayland else "x11"),
                             *(["--enable-wayland-ime", "--wayland-text-input-version=3"] if wayland else []), app, page.as_uri())
            else:
                rows.append(dict(host="electron", status="not_run", reason="supply --electron /path/to/electron"))
        except Exception as error:
            if isinstance(error, subprocess.CalledProcessError) and error.output:
                (output / "failed-command.log").write_text(error.output)
                print(error.output, flush=True)
            rows.append(dict(host="suite", status="failed", reason=str(error)))
            raise
        finally:
            for process in reversed(processes.copy()):
                stop(process)
            for log in logs:
                log.close()
            report = dict(schemaVersion=1, **tested(), environment="headless sway; not GNOME/KDE or real display acceptance" if wayland else "private Xvfb/X11 + Xfwm4; not GNOME/KDE or Wayland acceptance", hosts=rows)
            (output / "results.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
            print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
