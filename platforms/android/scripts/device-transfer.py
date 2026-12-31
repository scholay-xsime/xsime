#!/usr/bin/env python3
"""The computer, and the user in front of it, for the instrumentation mode `device-transfer`.

  device-transfer.py <http://127.0.0.1:port> <computer command> <port for the test>

The service is a practice service on this machine, the computer is `xsime-service-device` (see
Shared/ServiceCore/tools/two_devices.py). The test on the emulator reaches both through `adb
reverse` and sends one JSON line for each thing to happen. Everything in it is invented.
"""
import json
import pathlib
import socketserver
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3] / "Shared/ServiceCore/tools"))
from two_devices import Device, Pages  # noqa: E402


def main():
    service, command, port = sys.argv[1], sys.argv[2], int(sys.argv[3])
    if not service.startswith("http://127.0.0.1:"):
        raise SystemExit("a practice service on this machine only")
    with tempfile.TemporaryDirectory() as folder:
        pages = Pages(service)
        devices = {}

        def answer(asked):
            what, name = asked["what"], asked.get("name", "书房的电脑")
            if what == "agree":
                return pages.agree(asked["page"])
            if what == "member":
                return pages.set_member(asked["on"])
            if what == "computer":
                devices[name] = Device(command, service, f"{folder}/{len(devices)}", "linux", name)
                devices[name].sign_in(pages)
                return devices[name].do("account")
            if what == "do":
                return devices[name].do(asked["command"])
            if what == "stop":
                return devices[name].stop()
            if what == "start":
                return devices[name].start()
            if what == "now":
                return devices[name].now
            raise ValueError(what)

        class Talk(socketserver.StreamRequestHandler):
            def handle(self):
                for line in self.rfile:
                    try:
                        said = {"result": answer(json.loads(line))}
                    except (Exception, SystemExit) as error:
                        said = {"error": f"{type(error).__name__}: {error}"}
                    self.wfile.write(json.dumps(said).encode() + b"\n")

        socketserver.TCPServer.allow_reuse_address = True
        with socketserver.TCPServer(("127.0.0.1", port), Talk) as server:
            print("ready", flush=True)
            try:
                server.serve_forever()
            finally:
                for device in devices.values():
                    device.process.kill()


if __name__ == "__main__":
    main()
