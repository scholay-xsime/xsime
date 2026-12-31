#!/usr/bin/env python3
"""Makes two devices work together through a practice service on this machine.

  two_devices.py <http://127.0.0.1:port> <computer> <phone>

Each device is a command that takes `<service> <folder> <platform> <name>` after it, as
`xsime-service-device` and the Swift one do. The service is the Center's
`rssd/local-site/serve.cjs --client xsime=xsime://sign-in`. Everything in it is invented.
"""
import http.cookiejar
import json
import os
import queue
import secrets
import shlex
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request

WIDTH, PUNCTUATION = "habit/wubi86/full_shape", "habit/wubi86/ascii_punct"


class Pages:
    """What the user does on the site's pages, and its owner at the Center."""

    def __init__(self, address):
        self.address, self.email, self.password = address, f"two-{secrets.token_hex(4)}@example.test", "stand-in-only-" + secrets.token_hex(12)
        self.browser = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        self.csrf, self.is_registered = None, False

    def call(self, path, body=None):
        headers = {"X-RSSD-CSRF": self.csrf} if self.csrf else {}
        if body is not None:
            headers |= {"Content-Type": "application/json", "Origin": self.address}
        request = urllib.request.Request(self.address + path, None if body is None else json.dumps(body).encode(), headers)
        with self.browser.open(request, timeout=20) as answer:
            return json.load(answer)

    def agree(self, page):
        session = self.call("/api/account/session")
        self.csrf = session.get("csrf")
        if not session.get("account"):
            self.call("/local/counts/clear", {})
            self.call("/api/account/sign-in" if self.is_registered else "/api/account/register", {"email": self.email, "password": self.password})
            self.is_registered = True
        query = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(page).query))
        asked = {"clientId": query["client_id"], "redirectUri": query["redirect_uri"], "codeChallenge": query["code_challenge"],
                 "codeChallengeMethod": query["code_challenge_method"], "state": query["state"]}
        self.call("/api/account/authorize/check", asked)
        return self.call("/api/account/authorize", asked)["callback"]

    def set_member(self, is_member):
        self.call("/local/membership", {"email": self.email, "until": "2099-12-31T16:00:00Z" if is_member else None})


class Device:
    def __init__(self, command, service, folder, platform, name):
        self.arguments, self.name = [*shlex.split(command), service, folder, platform, name], name
        self.start()

    def start(self):
        self.now, self.sent, self.changed = {}, 0, threading.Condition()
        self.process = subprocess.Popen(self.arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1, encoding="utf-8")
        threading.Thread(target=self.read, daemon=True).start()
        self.wait("ready", lambda: self.now.get("ready"))

    def read(self):
        for line in self.process.stdout:
            word, _, value = line.partition(" ")
            with self.changed:
                self.now[word] = json.loads(value)
                self.changed.notify_all()

    def do(self, command, seconds=20):
        """Says something and waits until it is done."""
        self.sent += 1
        number = self.sent
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        self.wait(command.split()[0] + " is done", lambda: self.now.get("done", 0) >= number, seconds)
        if "failed" in self.now:
            raise SystemExit(f"{self.name}: {command.split()[0]}: {self.now['failed']}")

    def wait(self, what, is_so, seconds=20):
        end = time.monotonic() + seconds
        with self.changed:
            while not is_so():
                left = end - time.monotonic()
                if left <= 0 or self.process.poll() is not None:
                    # A code lets a phone in: it is not for a log.
                    known = {word: value for word, value in self.now.items() if word not in ("page", "pairing")}
                    raise SystemExit(f"FAILED {self.name}: {what}\n{json.dumps(known, ensure_ascii=False, indent=1)}")
                self.changed.wait(min(left, 0.5))

    def sign_in(self, pages):
        self.now.pop("page", None)
        self.do("signin")
        self.wait("a page to sign in", lambda: "page" in self.now)
        self.do("answer " + pages.agree(self.now["page"]))
        self.wait("signed in", lambda: self.now.get("signed-in"))

    def stop(self):
        self.process.stdin.write("quit\n")
        self.process.stdin.flush()
        self.process.wait(20)

    def texts(self):
        return [one["text"] for one in self.now.get("texts", [])]

    def status(self, other):
        return next((one["status"] for one in self.now.get("devices", []) if one["name"] == other.name and one["status"] != "away"), None)


def main():
    service, computer_command, phone_command = sys.argv[1:4]
    if not service.startswith("http://127.0.0.1:"):
        raise SystemExit("a practice service on this machine only")
    start = time.monotonic()

    def good(what):
        print(f"ok {time.monotonic() - start:6.2f} s  {what}", flush=True)

    with tempfile.TemporaryDirectory() as folder:
        pages = Pages(service)
        names = os.environ.get("PLATFORMS", "linux android").split()
        computer = Device(computer_command, service, folder + "/computer", names[0], "书房的电脑")
        phone = Device(phone_command, service, folder + "/phone", names[1], "口袋里的手机")
        both = (computer, phone)

        def pair():
            computer.do("show")
            phone.do("scan " + computer.now["pairing"]["code"])
            computer.wait("asked about the phone", lambda: computer.now["pairing"]["state"] == "asking" and computer.now["pairing"]["name"] == phone.name)
            computer.do("allow")
            for one, other in (computer, phone), (phone, computer):
                one.wait("paired", lambda: one.status(other) == "paired")
                one.do("close")

        for one in both:
            one.sign_in(pages)
        for one, other in (computer, phone), (phone, computer):
            one.do("devices")
            one.wait("the other one in the list", lambda: one.status(other) == "unpaired")
        good("both signed in, each sees the other and does not trust it")
        pages.set_member(True)
        for one in both:
            one.do("account")
            one.wait("a member", lambda: one.now["may"] == {"send": True, "sync": True} and one.now["account"]["member"])
        good("both are members")
        pair()
        good("paired")

        texts = ["你好，世界 🙂", "第二条\u3000有\"引号\"和\\反斜线", "长" * 19_000]
        for one, other in (phone, computer), (computer, phone):
            for text in texts:
                one.do("send " + text)
            other.wait("all texts", lambda: other.texts() == texts)
            one.wait("all receipts", lambda: one.now["transfers"] == ["delivered"] * len(texts))
            if other.now["texts"][0]["from"] != one.name or other.now["texts"][0]["title"] != "试一试":
                raise SystemExit("FAILED who sent it, or its title")
        good("texts and receipts both ways")

        # One is off while the other one sends, and goes on where it was.
        for one, other in (phone, computer), (computer, phone):
            other.stop()
            one.do("send 它不在的时候")
            other.start()
            other.wait("what was sent meanwhile", lambda: other.texts() == [*texts, "它不在的时候"])
            one.wait("its receipt", lambda: one.now["transfers"] == ["delivered"] * (len(texts) + 1))
        good("each was off for a while")

        computer.do(f"set {WIDTH} on")
        for one in both:
            one.do("sync on")
        for one in both:
            one.wait("the first sync", lambda: one.now["sync"]["state"] == "up-to-date" and one.now["settings"].get(WIDTH) is True)
        phone.do(f"set {PUNCTUATION} on")
        computer.wait("the phone's setting", lambda: computer.now["settings"].get(PUNCTUATION) is True)
        computer.do(f"set {WIDTH} off")
        phone.wait("the computer's setting", lambda: phone.now["settings"].get(WIDTH) is False)
        good("settings both ways")

        computer.do("remove " + phone.name)
        phone.wait("removed and signed out", lambda: not phone.now["signed-in"])
        phone.sign_in(pages)
        phone.do("account")
        phone.wait("a member again", lambda: phone.now["may"]["send"])
        computer.do("devices")
        computer.wait("the phone as a new device", lambda: computer.status(phone) == "unpaired")
        pair()
        phone.do("send 重新配对以后")
        computer.wait("a text of the new device", lambda: computer.texts()[-1] == "重新配对以后")
        good("removed, signed in as a new device, paired again")

        phone.do("rename 换了名字的手机")
        phone.name = "换了名字的手机"
        computer.wait("the new name", lambda: computer.status(phone) == "paired")
        good("a new name")

        phone.do("signout")
        phone.wait("signed out", lambda: not phone.now["signed-in"])
        computer.do("devices")
        computer.wait("the phone is gone", lambda: computer.status(phone) is None)
        good("signed out")
        for one in both:
            one.stop()


if __name__ == "__main__":
    main()
