"""The installed program on a private desktop: refused while disabled, one window, closed with its plug-in."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

binary, plugins, probe = sys.argv[1:]
TITLE = '^电音演奏$'


def wait(predicate, reason, seconds=15):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(.05)
    raise AssertionError(reason)


with tempfile.TemporaryDirectory(prefix='xsime-music-process-') as temporary:
    root = Path(temporary)
    # No sound server: the window must say so, not fail.
    env = dict(os.environ, RIMES_USER_DIR=str(root), XDG_RUNTIME_DIR=str(root), GTK_IM_MODULE='gtk-im-context-simple', NO_AT_BRIDGE='1')

    def change(operation):
        rows = json.loads(subprocess.check_output([plugins, '--list'], env=env))
        rows = rows if isinstance(rows, list) else rows['plugins']
        entry = next(row for row in rows if row['id'] == 'builtin.music')
        request = json.dumps({'op': operation, 'id': 'builtin.music', 'grant': entry['grant']})
        answer = json.loads(subprocess.run([plugins, '--request'], input=request, env=env, capture_output=True, text=True).stdout)
        assert answer['ok'], (operation, answer)

    def windows():
        return subprocess.run(['xdotool', 'search', '--onlyvisible', '--name', TITLE], env=env, capture_output=True, text=True).stdout.split()

    def start():
        return subprocess.Popen([binary], env=env, stderr=subprocess.PIPE, text=True)

    refused = start()
    wait(windows, 'nothing says that the plug-in is not enabled')
    subprocess.run(['xdotool', 'windowactivate', '--sync', windows()[0], 'key', 'Escape'], env=env, check=True)
    assert refused.wait(timeout=10) == 1, 'a disabled plug-in opened its window'

    subprocess.run([probe, '--install', str(root)], env=env, check=True)
    change('enable')
    first = start()
    wait(windows, 'no window')
    window = windows()
    time.sleep(.5)
    assert first.poll() is None, first.stderr.read()
    assert start().wait(timeout=10) == 0 and windows() == window, 'a second start opened a second window'
    change('disable')
    assert first.wait(timeout=10) == 0, 'the window stays after its plug-in was switched off'

    change('enable')
    again = start()
    wait(windows, 'no window after enabling again')
    subprocess.run(['xdotool', 'windowactivate', '--sync', windows()[0], 'key', 'alt+F4'], env=env, check=True)
    assert again.wait(timeout=10) == 0, 'closing the window leaves the program'
print('PASS: rimes-music process')
