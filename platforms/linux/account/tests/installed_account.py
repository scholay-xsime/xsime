"""The installed rimes-account starts, and says that nobody is signed in or why it cannot know."""
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory(prefix="xsime-installed-account-") as root:
    env = {**os.environ, "RIMES_USER_DIR": root, "RIMES_ACCOUNT_QUIET_MS": "200", "RIMES_ACCOUNT_ADDRESS": "http://127.0.0.1:9"}
    helper = subprocess.Popen([sys.argv[1]], env=env)
    name = b"\0org.scholay.rimes.account." + hashlib.sha256(os.path.normpath(root).encode()).hexdigest()[:32].encode()

    def call(word):
        for _ in range(200):
            with socket.socket(socket.AF_UNIX) as line:
                try:
                    line.connect(name)
                except ConnectionRefusedError:
                    time.sleep(0.05)
                    continue
                stream = line.makefile("rw", encoding="utf-8")
                assert json.loads(stream.readline())["hello"] == 1
                stream.write(json.dumps({"call": word, "arguments": {}}) + "\n")
                stream.flush()
                return json.loads(stream.readline())
        raise SystemExit("rimes-account does not answer")

    assert call("showAccount") == {"result": True}
    state = call("state")["result"]
    assert state["phase"] == "signedOut" and (state["loaded"] or state["error"]["message"]), state
    assert helper.wait(20) == 0
    assert Path(root, "service").stat().st_mode & 0o777 == 0o700
print("The account service answers")
