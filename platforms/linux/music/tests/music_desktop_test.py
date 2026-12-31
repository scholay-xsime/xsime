#!/usr/bin/env python3
"""Real key events, a window manager and Fcitx5 with 犀术IME: the playing keys reach the music window only.

usage: music_desktop_test.py BUILD_DIR STAGED_DATA (inside dbus-run-session and xvfb-run)
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

build, shared = (Path(value).resolve() for value in sys.argv[1:3])
assert os.environ.get('DISPLAY') and os.environ.get('DBUS_SESSION_BUS_ADDRESS'), 'use dbus-run-session and xvfb-run'
WINDOW, OTHER = '^电音演奏$', '^xsime-other$'

with tempfile.TemporaryDirectory(prefix='xsime-music-desktop-') as raw:
    root = Path(raw)
    env = dict(os.environ, HOME=str(root / 'home'), XDG_RUNTIME_DIR=str(root / 'runtime'), XDG_CONFIG_HOME=str(root / 'config'),
               XDG_DATA_HOME=str(root / 'data'), XDG_CACHE_HOME=str(root / 'cache'), RIMES_USER_DIR=str(root / 'user'),
               RIMES_SHARED_DIR=str(shared), RIMES_BUFFER_HEADLESS='1', RIMES_CAPSULE_HEADLESS='1', RIMES_BUFFER_AUTO_CAPTURE='0',
               GTK_IM_MODULE='fcitx', XMODIFIERS='@im=fcitx', NO_AT_BRIDGE='1')
    for name in ('HOME', 'XDG_RUNTIME_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        Path(env[name]).mkdir(mode=0o700, parents=True, exist_ok=True)
    (root / 'config/fcitx5').mkdir()
    (root / 'config/fcitx5/profile').write_text(
        '[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=rimes\n\n[Groups/0/Items/0]\nName=rimes\n\n[GroupOrder]\n0=Default\n')
    for kind in ('addon', 'inputmethod'):
        out = root / 'data/fcitx5' / kind
        out.mkdir(parents=True)
        shutil.copyfile(build / 'test-data' / kind / 'rimes.conf', out / 'rimes.conf')
    arch = subprocess.check_output(['dpkg-architecture', '-qDEB_HOST_MULTIARCH'], text=True).strip()
    env['FCITX_ADDON_DIRS'] = f'{build}:/usr/lib/{arch}/fcitx5'
    processes = []

    def start(name, *args):
        with (root / f'{name}.log').open('w') as log:
            processes.append(subprocess.Popen(args, env=env, stdout=log, stderr=log))

    def run(*args):
        return subprocess.check_output(args, env=env, text=True, stderr=subprocess.STDOUT).strip()

    def wait(ready, reason, seconds=30):
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            assert all(process.poll() is None for process in processes), f'a process ended while waiting: {reason}'
            try:
                if ready():
                    return
            except (FileNotFoundError, json.JSONDecodeError, subprocess.CalledProcessError):
                pass
            time.sleep(.02)
        raise AssertionError(f'{reason}: {state()}')

    def state():
        return json.loads((root / 'state.json').read_text())

    def command(value):
        (root / 'command.tmp').write_text(value)
        (root / 'command.tmp').rename(root / 'command')

    def plugins(request):
        program = str(build / 'runtime/rimes-plugins')
        answer = subprocess.run([program, '--request' if request else '--list'], input=json.dumps(request), env=env, capture_output=True, text=True)
        value = json.loads(answer.stdout)
        return {'plugins': value} if isinstance(value, list) else value

    def typed():
        return (root / 'typed').read_text() if (root / 'typed').exists() else ''

    def focus(name):
        run('xdotool', 'windowactivate', '--sync', run('xdotool', 'search', '--name', name).split()[0])

    try:
        start('wm', 'xfwm4', '--compositor=off')
        wait(lambda: '_NET_ACTIVE_WINDOW' in run('xprop', '-root', '_NET_SUPPORTED'), 'no window manager')
        run('dbus-update-activation-environment', 'DISPLAY', 'XDG_RUNTIME_DIR', 'XDG_DATA_HOME', 'XDG_CONFIG_HOME', 'HOME')
        start('fcitx', 'fcitx5', '--disable=wayland,kimpanel,notificationitem')
        wait(lambda: 'true' in run('gdbus', 'call', '--session', '--dest', 'org.freedesktop.DBus', '--object-path', '/org/freedesktop/DBus',
                                   '--method', 'org.freedesktop.DBus.NameHasOwner', 'org.fcitx.Fcitx5'), 'no Fcitx')
        start('music', str(build / 'music/rimes-music-desktop-probe'), str(root))
        wait(lambda: run('xdotool', 'search', '--name', WINDOW) and run('xdotool', 'search', '--name', OTHER), 'no windows')

        # The input method is on and composes in an ordinary text field.
        focus(OTHER)
        wait(lambda: 'librime deploy finished' in (root / 'fcitx.log').read_text(), 'no deployment', 90)
        run('fcitx5-remote', '-o')
        run('xdotool', 'type', '--delay', '90', 'nihao')
        run('xdotool', 'key', 'space')
        wait(lambda: typed() == '你好', 'the input method does not compose')

        focus(WINDOW)
        wait(lambda: state()['ready'], 'the instrument does not start')
        run('xdotool', 'keydown', 'n', 'keydown', 'i')
        wait(lambda: state()['pressed'] == 2 and len(state()['notes']) == 2, 'two held keys are not two notes')
        time.sleep(1.2)  # longer than the delay of key repeat
        assert state()['pressed'] == 2 and len(state()['notes']) == 2, state()
        run('xdotool', 'keyup', 'n', 'keyup', 'i')
        wait(lambda: state()['pressed'] == 0, 'a note stays')
        run('xdotool', 'key', 'Tab')
        wait(lambda: state()['recording'], 'Tab does not reach the instrument')
        run('xdotool', 'key', 'Escape')
        wait(lambda: not state()['recording'], 'Escape does not reach the instrument')
        assert any((root / 'sound').read_bytes()), 'only silence was played'

        # Digits typed into the tempo go through the input method and are not notes.
        command('tempo')
        wait(lambda: state()['editing'], 'the tempo does not take the focus')
        run('xdotool', 'type', '--delay', '60', '96')
        run('xdotool', 'key', 'Return')
        wait(lambda: state()['bpm'] == 96 and not state()['editing'], 'the tempo cannot be typed')
        assert state()['pressed'] == 0 and not state()['drums'], state()

        # Another window takes the focus while a key is down.
        run('xdotool', 'keydown', 'q')
        wait(lambda: state()['pressed'] == 1, 'the keys did not come back after the tempo')
        focus(OTHER)
        wait(lambda: not state()['active'] and state()['pressed'] == 0 and not state()['notes'], 'a note goes on in the background')
        run('xdotool', 'keyup', 'q')
        run('xdotool', 'type', '--delay', '90', 'nihao')
        run('xdotool', 'key', 'space')
        wait(lambda: typed().count('你好') == 2, 'the input method was left in a wrong state')
        assert not state()['active'] and state()['pressed'] == 0, state()
        command('quit')
        assert processes.pop().wait(timeout=10) == 0

        # The way people open it: refused while the plug-in is off, then the program itself.
        launch = [str(build / 'runtime/rimes-launch'), 'music']
        result = lambda: subprocess.run(launch, env=env, capture_output=True, text=True, timeout=30)
        assert result().returncode != 0, 'a plug-in that is not installed was opened'
        run(str(build / 'music/rimes-music-desktop-probe'), '--install', env['RIMES_USER_DIR'])
        grant = lambda: next(row['grant'] for row in plugins(None)['plugins'] if row['id'] == 'builtin.music')
        assert plugins({'op': 'enable', 'id': 'builtin.music', 'grant': grant()})['ok']
        wait(lambda: result().returncode == 0, 'the launcher does not open the enabled plug-in')
        wait(lambda: run('xdotool', 'search', '--onlyvisible', '--name', WINDOW), 'no window from the launcher')
        assert plugins({'op': 'disable', 'id': 'builtin.music', 'grant': grant()})['ok']
        wait(lambda: subprocess.run(['xdotool', 'search', '--onlyvisible', '--name', WINDOW], env=env, capture_output=True).stdout == b'',
             'the window outlives its plug-in')
        print('PASS: notes, repeat, Tab and Escape with 犀术IME on; tempo; silence without the focus; opened by the launcher')
    except Exception:
        for name in ('state.json', 'typed', 'music.log', 'fcitx.log'):
            if (root / name).exists():
                print(name, (root / name).read_text()[-4000:])
        raise
    finally:
        for process in reversed(processes):
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
