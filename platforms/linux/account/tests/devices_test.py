#!/usr/bin/env python3
"""This computer as one of the account's devices: rimes-account and another client of ServiceCore,
xsime-service-device, at a stand-in for the service. With XSIME_E2E_URL also at a practice service.

    devices_test.py HELPER PROBE PHONE CLOCK [TESTS]
"""
import base64
import json
import os
from pathlib import Path
import signal
import shutil
import sys
import threading
import time
import unittest

PHONE, CLOCK = (Path(path).resolve() for path in sys.argv[3:5])
del sys.argv[3:5]
HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[3] / "Shared/ServiceCore/tools")]
import qr_reader  # noqa: E402
from account_test import PRACTICE, AccountTest, PracticePages  # noqa: E402
from two_devices import Device  # noqa: E402

INBOX = "builtin.mailbox.inbox"
PUNCTUATION = "habit/wubi86/ascii_punct"
SPEAK = "translation/speak"


class Phone(Device):
    def end(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.process.stdin.close()
        self.process.stdout.close()

    def pairing(self):
        return self.now["pairing"]["state"]

    def error(self):
        return self.now["pairing"]["error"]

    def scan(self, code):
        self.do("scan " + code)


class DevicesTest(AccountTest):
    def setUp(self):
        super().setUp()
        self.env["RIMES_MAILBOX"] = str(self.notifier("true"))
        self.phones = 0

    def notifier(self, then):
        """In the place of Mailbox: writes down what it is told, and does something."""
        program = self.root / "rimes-mailbox"
        program.write_text(f'#!/bin/sh\necho "$@" >> {self.root}/told\n{then}\n')
        program.chmod(0o700)
        self.env["DISPLAY"] = ":none"
        return program

    def told(self):
        return (self.root / "told").read_text().splitlines() if (self.root / "told").exists() else []

    def phone(self, name="口袋里的手机", address=None):
        self.phones += 1
        phone = Phone(str(PHONE), address or self.env["RIMES_ACCOUNT_ADDRESS"], str(self.root / f"phone-{self.phones}"), "android", name)
        self.addCleanup(phone.end)
        return phone

    def page(self):
        """我的设备 is on the screen."""
        page = self.probe("watch", "devices")
        self.shown(page, lambda now: True)
        self.result("showDevices")
        return page

    def shown(self, page, wanted, patience=20):
        """Waits until the page shows it, and gives back all it shows of the devices."""
        now = getattr(page, "now", None)  # a page is told only what is new
        if not now or not wanted(now):
            now = page.now = page.next(lambda line: "devices" in line and wanted(line["devices"]), patience)["devices"]
        return now

    def devices(self):
        watch = self.probe("watch", "devices")
        state = watch.next()["devices"]
        watch.stop()
        return state

    def is_so(self, wanted, patience=20):
        """Waits until the state of the devices is like this, and gives it back."""
        watch = self.probe("watch", "devices")
        state = self.shown(watch, wanted, patience)
        watch.stop()
        return state

    def is_at_rest(self):
        """The process neither works nor asks the service, though its state is known to no page."""
        def used():
            [process] = self.helpers()
            fields = Path(f"/proc/{process}/stat").read_text().rpartition(")")[2].split()
            return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"), len(self.site.paths)
        before = used()
        time.sleep(4)
        after = used()
        self.assertLess(after[0] - before[0], 0.2)
        self.assertLess(after[1] - before[1], 4)

    def becomes(self, state, patience=20):
        """Waits for what became of the text that was sent last."""
        return self.is_so(lambda now: [one["state"] for one in now["transfers"][:1]] == [state], patience)

    def pair(self, phone=None):
        """Both signed in and paired. Gives back the phone, and its number."""
        if phone is None:
            phone = self.phone()
            phone.sign_in(self.site)
        page = self.page()
        self.result("showCode")
        phone.scan(self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"])
        self.shown(page, lambda now: now["pairing"]["state"] == "asking")
        self.result("allowPairing")
        now = self.shown(page, lambda now: now["pairing"]["state"] == "paired" and any(one["status"] == "paired" for one in now["devices"]))
        phone.wait("paired", lambda: phone.pairing() == "paired")
        self.result("closePairing")
        page.stop()
        return phone, next(one["id"] for one in now["devices"] if one["name"] == phone.name)

    def mailbox(self):
        file = self.root / "data/mailbox/mailbox.json"
        return json.loads(file.read_text())["threads"] if file.exists() else []

    def received(self):
        return [thread["messages"][0]["body"] for thread in self.mailbox()]

    def transfer(self, identity):
        return next(one for one in self.devices()["transfers"] if one["id"] == identity)

    def plugin(self, identity, on):
        file = self.root / f"data/plugins/{identity}.state.json"
        state = json.loads(file.read_text()) | {"enabled": on, "grant": os.urandom(16).hex()}
        new = file.with_suffix(".new")
        new.write_text(json.dumps(state))
        new.chmod(0o600)
        new.rename(file)

    def change(self, change):
        """What the user does in the settings window."""
        file = self.root / "data/configuration/preferences.json"
        settings = json.loads(file.read_text())
        change(settings)
        new = file.with_suffix(".new")
        new.write_text(json.dumps(settings | {"revision": os.urandom(16).hex()}))
        new.chmod(0o600)
        new.rename(file)


class Alone(DevicesTest):
    """Without another device."""

    def test_not_signed_in(self):
        page = self.page()
        state = self.shown(page, lambda now: True)
        self.assertEqual((state["signedIn"], state["canSend"], state["canSync"], state["devices"]), (False, False, False, []))
        reply = self.call("send", text="你好", device="a" * 26)
        self.assertEqual((reply["kind"], reply["message"]), ("send", "请先登录。"))
        self.result("showCode")
        self.assertNotIn(self.devices()["pairing"]["state"], ("showing", "asking"))
        self.assertEqual(self.site.paths, [])
        phones = self.probe("watch", "phones")
        self.assertEqual(phones.next(), {"phones": [], "canSend": False, "membersOnly": "这是会员功能。"})

    def test_not_a_member(self):
        self.site.membership = None
        self.sign_in()
        state = self.shown(self.page(), lambda now: now["signedIn"] and now["name"])
        self.assertEqual((state["canSend"], state["canSync"]), (False, False))
        self.result("setSync", on=True)
        self.assertNotEqual(self.devices()["sync"]["state"], "upToDate")
        self.assertEqual(self.site.devices.objects, {})
        self.assertFalse(self.call("send", text="你好", device="a" * 26)["ok"])

    def test_nothing_is_paired(self):
        self.sign_in()
        other = self.phone("另一台")
        other.sign_in(self.site)
        state = self.shown(self.page(), lambda now: now["unpaired"])
        self.assertEqual(([one["name"] for one in state["unpaired"]], state["devices"], state["recipients"]), (["另一台"], [], []))
        self.assertEqual(self.probe("watch", "phones").next()["phones"], [])
        reply = self.call("send", text="你好", device=state["unpaired"][0]["id"])
        self.assertEqual(reply["message"], "还没有和那台设备配对。")

    def test_its_name(self):
        self.sign_in()
        page = self.page()
        self.shown(page, lambda now: now["name"])
        self.result("rename", name="书房的电脑")
        self.shown(page, lambda now: now["name"] == "书房的电脑")
        other = self.phone()
        other.sign_in(self.site)
        other.do("devices")
        other.wait("the new name", lambda: any(one["name"] == "书房的电脑" for one in other.now["devices"]))


class Pairing(DevicesTest):
    def setUp(self):
        super().setUp()
        self.sign_in()
        self.other = self.phone()
        self.other.sign_in(self.site)

    def ask(self, page):
        self.result("showCode")
        self.other.scan(self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"])
        return self.shown(page, lambda now: now["pairing"]["state"] == "asking")["pairing"]

    def test_the_code_is_for_the_page_alone(self):
        account, phones, page = self.probe("watch"), self.probe("watch", "phones"), self.page()
        self.result("showCode")
        code = self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"]
        self.assertEqual((len(code), code[:11]), (77, "XSIME-PAIR:"))  # 77 characters are what the QR code is made for
        [rows] = self.probe("qr", code).rest()
        self.assertEqual(qr_reader.read(rows), code)
        time.sleep(0.5)
        for other in (account, phones):
            other.stop()
            self.assertNotIn(code, json.dumps(other.rest()))
        self.assertNotIn("devices", self.probe("watch").next())
        for file in (self.root / "data").rglob("*"):
            if file.is_file():
                self.assertNotIn(code.encode(), file.read_bytes(), file)

    def test_the_drawn_code(self):
        """Whatever the characters of a code, a phone reads them."""
        for _ in range(24):
            text = "XSIME-PAIR:" + base64.urlsafe_b64encode(os.urandom(49)).decode().rstrip("=")
            [rows] = self.probe("qr", text).rest()
            self.assertEqual(qr_reader.read(rows), text)

    def test_refused_here(self):
        page = self.page()
        asking = self.ask(page)
        self.assertIn("口袋里的手机", asking["question"])
        self.assertEqual(self.devices()["devices"], [])
        self.result("declinePairing")
        self.other.wait("told no", lambda: self.other.pairing() == "failed")
        self.assertEqual(self.other.error(), "电脑上选择了不允许。")
        self.assertEqual(self.devices()["devices"], [])

    def test_expired(self):
        """The code is good for five minutes. Then it lets nobody in, and the page says so."""
        clock = self.root / "clock"
        clock.write_bytes(bytes(8))
        self.end_helper()
        self.env.update(LD_PRELOAD=str(CLOCK), XSIME_CLOCK_SHIFT=str(clock), XSIME_CLOCK_PROGRAM="rimes-account", XSIME_CLOCK_WALL="1")
        page = self.page()
        self.shown(page, lambda now: now["signedIn"] and now["name"])
        self.result("showCode")
        code = self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"]
        with clock.open("r+b") as file:
            file.write((301_000).to_bytes(8, "little"))
        failed = self.shown(page, lambda now: now["pairing"]["state"] == "failed", 40)["pairing"]
        self.assertEqual((failed["failure"], failed["code"]), ("二维码已过期，请重新配对。", ""))
        self.other.scan(code)
        time.sleep(3)
        state = self.devices()
        self.assertEqual((state["devices"], state["pairing"]["state"]), ([], "failed"))

    def test_the_window_goes(self):
        """A code that nobody sees any more lets nobody in, also when the window was killed."""
        page = self.page()
        self.result("showCode")
        code = self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"]
        page.process.kill()
        time.sleep(8)
        self.other.scan(code)
        time.sleep(3)
        state = self.devices()
        self.assertEqual((state["devices"], state["pairing"]["state"]), ([], "idle"))

    def test_the_page_of_the_settings(self):
        """It is about the devices, too, but no code is on it: it does not get one, and keeps none alive."""
        page = self.page()
        self.result("showCode")
        self.shown(page, lambda now: now["pairing"]["state"] == "showing")
        other = self.probe("watch", "sync")
        self.assertNotIn("pairing", other.next()["devices"])
        page.stop()
        time.sleep(6)
        self.assertEqual(self.devices()["pairing"]["state"], "idle")

    def test_the_page_is_drawn_anew(self):
        page = self.page()
        self.result("showCode")
        code = self.shown(page, lambda now: now["pairing"]["state"] == "showing")["pairing"]["code"]
        page.stop()
        page = self.probe("watch", "devices")
        time.sleep(4)
        self.assertEqual(self.devices()["pairing"]["code"], code)

    def test_removed(self):
        _, device = self.pair(self.other)
        phones = self.probe("watch", "phones")
        now = phones.next()
        self.assertEqual((now["phones"], now["canSend"]), ([{"id": device, "name": "口袋里的手机"}], True))
        self.result("remove", device=device)
        phones.next(lambda line: line["phones"] == [])
        self.assertEqual(self.devices()["devices"], [])
        self.other.wait("signed out", lambda: not self.other.now["signed-in"])
        self.assertEqual(self.call("send", text="你好", device=device)["message"], "还没有和那台设备配对。")


class Texts(DevicesTest):
    def setUp(self):
        super().setUp()
        self.sign_in()
        self.other, self.device = self.pair()

    def test_each_way(self):
        text = "明天下午三点开会。\n带上第二版的图。😀 " + "长" * 3000
        sent = self.result("send", text=text, device=self.device, title="会议")
        self.other.wait("the text", lambda: self.other.texts() == [text])
        self.becomes("delivered")
        self.assertEqual(self.transfer(sent["id"])["stateText"], "“口袋里的手机”已收到")
        self.other.do("send 从手机来的一句话")
        self.until(self.received)
        [thread] = self.mailbox()
        self.assertEqual((thread["messages"][0]["body"], thread["source"]["displayName"], thread["title"]), ("从手机来的一句话", "口袋里的手机", "试一试"))
        # It waits for the user, and Mailbox tells them about it.
        self.assertEqual((thread["review"]["state"], thread["unread"], thread["source"]["identifier"]), ("pending", True, "device:" + self.device))
        self.until(lambda: self.told() == [f"--notify-thread {thread['id']}"])
        self.other.wait("told that it arrived", lambda: self.other.now["transfers"] == ["delivered"])

    def test_the_other_one_is_off(self):
        self.other.stop()
        sent = self.result("send", text="等你开机", device=self.device)
        self.becomes("sent")
        self.assertEqual(self.transfer(sent["id"])["stateText"], "已发出，等待“口袋里的手机”接收")
        self.other.start()
        self.other.wait("the text", lambda: self.other.texts() == ["等你开机"])
        self.becomes("delivered", 40)

    def test_without_a_network(self):
        self.site.close()
        started = time.monotonic()
        sent = self.result("send", text="先记着", device=self.device)
        self.assertLess(time.monotonic() - started, 5)
        self.assertEqual((sent["state"], sent["stateText"]), ("waiting", "还没发出，连上网络后自动发送"))
        # Also across a restart of the computer.
        self.end_helper()
        self.site.open()
        self.result("state")
        self.becomes("delivered", 60)
        self.other.wait("the text", lambda: self.other.texts() == ["先记着"], 40)

    def test_removed_while_sending(self):
        self.site.close()
        self.result("send", text="来不及了", device=self.device)
        self.result("remove", device=self.device)
        state = self.devices()
        self.assertEqual((state["devices"], state["recipients"]), ([], []))
        self.site.open()
        self.other.wait("signed out", lambda: not self.other.now["signed-in"], 60)
        self.assertEqual(self.other.texts(), [])
        self.assertNotIn("sent", [one["state"] for one in self.devices()["transfers"]])

    def test_signed_out_there_while_sending(self):
        self.other.do("signout")
        self.is_so(lambda now: [one["status"] for one in now["devices"]] == ["away"], 40)
        reply = self.call("send", text="你在吗", device=self.device)
        said = reply["message"] if not reply["ok"] else self.becomes("failed")["transfers"][0]["stateText"]
        self.assertEqual(said, "没有发出：“口袋里的手机”目前没有登录这个账号")

    def test_the_same_one_twice(self):
        """The process dies after the text is in Mailbox and before the service knows."""
        self.notifier("[ -e %s/once ] || { touch %s/once; kill -9 $(cat %s/pid); }" % ((self.root,) * 3))
        self.site.devices.ack_waits = threading.Event()
        (self.root / "pid").write_text(str(self.helpers()[0]))
        self.other.do("send 只有一次")
        self.until(lambda: not self.helpers())
        self.site.devices.ack_waits.set()
        self.assertEqual(self.received(), ["只有一次"])
        self.assertTrue(self.site.devices.waiting[self.device_here()], "the service has forgotten it already")
        self.result("state")
        self.other.wait("told that it arrived", lambda: self.other.now["transfers"] == ["delivered"], 40)
        self.assertEqual(self.received(), ["只有一次"])
        self.assertFalse(self.site.devices.waiting[self.device_here()])

    def device_here(self):
        return next(device for device in self.site.devices.records if device != self.device)

    def test_sent_again_by_the_service(self):
        self.other.do("send 一次")
        self.until(self.received)
        again = dict(self.site.devices.last)
        self.other.wait("told that it arrived", lambda: self.other.now["transfers"] == ["delivered"])
        with self.site.lock:
            self.site.devices.receipts += 1
            self.site.devices.waiting[self.device_here()].append(again | {"receipt": str(self.site.devices.receipts)})
            self.site.devices.tell(("relay", {"waiting": True}))
        self.until(lambda: not self.site.devices.waiting[self.device_here()])
        self.assertEqual(self.received(), ["一次"])

    def test_no_place_for_it(self):
        """With 收件 switched off a text stays at the service. Switched on, it comes."""
        self.other.do("send 一")
        self.until(self.received)
        self.plugin(INBOX, False)
        self.other.do("send 二")
        time.sleep(3)
        self.assertEqual(self.received(), ["一"])
        self.assertTrue(self.site.devices.waiting[self.device_here()])
        self.is_at_rest()
        page = self.page()
        self.assertIn("“收件”关着", self.shown(page, lambda now: now.get("waiting"))["waiting"])
        self.plugin(INBOX, True)
        self.until(lambda: self.received() == ["一", "二"], 40)
        self.shown(page, lambda now: not now["waiting"])

    def test_at_rest(self):
        """A process that waits for texts and settings costs nothing, also after a change of the settings."""
        self.result("setSync", on=True)
        self.other.do("send 一")
        self.until(self.received)
        self.change(lambda settings: settings["inputOptions"].update({"builtin:wubi86": {"ascii_punct": True}}))
        time.sleep(5)
        self.is_at_rest()

    def test_a_place_just_after(self):
        """Switched on in the moment in which a text is turned away, it still comes."""
        self.other.do("send 先来的")
        self.until(self.received)
        for number in range(8):
            self.plugin(INBOX, False)
            self.other.do(f"send {number}")
            time.sleep(0.05 * number)
            self.plugin(INBOX, True)
            self.until(lambda: str(number) in self.received(), 40)
            self.end_helper()
            self.result("state")  # a new process, which has looked at nothing yet

    def test_mailbox_is_full(self):
        self.other.do("send 零")
        self.until(self.received)
        file = self.root / "data/mailbox/mailbox.json"
        document = json.loads(file.read_text())
        [first] = document["threads"]
        for number in range(1, 50):
            thread = json.loads(json.dumps(first))
            thread["id"] = thread["messages"][0]["id"] = thread["review"]["messageID"] = f"00000000-0000-4000-8000-{number:012}"
            document["threads"].append(thread | {"sequence": number + 1})
        document["nextSequence"] = 51

        def write():
            new = file.with_suffix(".new")
            new.write_text(json.dumps(document))
            new.chmod(0o600)
            new.rename(file)
        write()
        self.other.do("send 最后")
        time.sleep(3)
        self.assertEqual(len(self.mailbox()), 50)
        page = self.page()
        self.assertIn("待处理的太多", self.shown(page, lambda now: now.get("waiting"))["waiting"])
        # One of them is read, and that is enough.
        document["threads"][7]["unread"] = False
        write()
        self.until(lambda: self.received()[-1] == "最后")
        self.shown(page, lambda now: not now["waiting"])

    def test_nobody_opens_a_window(self):
        """It goes on by itself after a new start of the desktop, and stays for as long as it is needed."""
        self.end_helper()
        self.env["RIMES_ACCOUNT_QUIET_MS"] = "300"
        self.probe("call", "state").rest()
        self.other.do("send 早上好")
        self.until(self.received)
        time.sleep(2)
        self.assertEqual(len(self.helpers()), 1)
        self.result("remove", device=self.device)
        self.until(lambda: not self.helpers(), 30)

    def test_an_update_takes_over(self):
        self.end_helper()
        program = self.root / "rimes-account"
        shutil.copy(self.env["RIMES_ACCOUNT"], program)
        self.env["RIMES_ACCOUNT"] = str(program)
        self.probe("watch", "phones").next()  # the Buffer is open all the time
        [old] = self.helpers()
        new = self.root / "new"
        shutil.copy(program, new)
        new.rename(program)  # as dpkg does
        self.until(lambda: self.helpers() == [old] and Path(f"/proc/{old}/exe").resolve() == program and "deleted" not in os.readlink(f"/proc/{old}/exe"), 40)
        self.other.do("send 新的一版")
        self.until(self.received)

    def test_a_locked_keyring(self):
        """After a start of the desktop with a locked keyring nobody is asked for its password, and nothing is lost."""
        self.end_helper()
        self.lock()
        self.result("state")
        self.other.do("send 等一等")
        time.sleep(4)
        self.assertEqual(self.received(), [])
        self.assertEqual(self.gdbus("org.freedesktop.secrets", "/org/freedesktop/secrets", "org.freedesktop.DBus.Properties.Get", "org.freedesktop.Secret.Service", "Collections").returncode, 0)
        self.assertFalse(self.prompts())
        self.keyring.kill()
        self.keyring.wait()
        self.keyring = self.unlock()
        self.until(self.received, 40)
        self.assertEqual(self.received(), ["等一等"])

    def prompts(self):
        said = self.gdbus("org.freedesktop.secrets", "/org/freedesktop/secrets/prompt", "org.freedesktop.DBus.Introspectable.Introspect").stdout
        return "<node name=" in said


class Settings(DevicesTest):
    def setUp(self):
        super().setUp()
        self.sign_in()
        self.other, self.device = self.pair()

    def habit(self):
        return self.settings()["inputOptions"].get("builtin:wubi86", {}).get("ascii_punct")

    def speaks(self):
        return self.settings()["plugins"].get("builtin.apple-translation", {}).get("speech", False)

    def both_on(self):
        self.other.do("sync on")
        self.other.wait("synced", lambda: self.other.now["sync"]["state"] == "up-to-date")
        self.result("setSync", on=True)
        self.is_so(lambda now: now["sync"]["state"] == "upToDate", 40)

    def test_each_way(self):
        self.other.do(f"set {PUNCTUATION} on")
        theme = self.settings()["theme"]
        self.both_on()
        self.assertIs(self.habit(), True)
        # Changed in the settings window, and nobody tells rimes-account.
        self.change(lambda settings: settings["inputOptions"].update({"builtin:wubi86": {"ascii_punct": False, "own_switch": True}}))
        self.other.wait("the change", lambda: self.other.now["settings"].get(PUNCTUATION) is False, 40)
        self.other.do(f"set {SPEAK} on")
        self.until(self.speaks, 40)
        settings = self.settings()
        self.assertEqual((settings["inputOptions"]["builtin:wubi86"], settings["theme"]), ({"ascii_punct": False, "own_switch": True}, theme))

    def test_changed_on_both_sides(self):
        """Different settings add up, and one that both have changed is the same on both in the end.

        Which of the two stays is not said: ServiceCore, like the Mac app, gives a change its time
        when it is first synced, so of two devices that were offline the later to sync wins.
        """
        self.both_on()
        self.site.close()
        self.change(lambda settings: settings["inputOptions"].update({"builtin:wubi86": {"ascii_punct": True, "full_shape": True}}))
        time.sleep(2)
        self.other.do(f"set {PUNCTUATION} off")
        self.other.do(f"set {SPEAK} on")
        self.site.open()
        def is_same():
            theirs = dict(self.other.now["settings"])
            return self.speaks() and self.habit() is theirs.pop(PUNCTUATION, None) and theirs == {SPEAK: True, "habit/wubi86/full_shape": True}
        self.until(is_same, 90)
        time.sleep(5)
        self.assertTrue(is_same())

    def test_a_file_that_cannot_be_read(self):
        self.both_on()
        file = self.root / "data/configuration/preferences.json"
        good = file.read_text()
        file.write_text(good[:40])
        self.other.do(f"set {PUNCTUATION} on")
        time.sleep(3)
        self.assertEqual(file.read_text(), good[:40])
        self.assertIs(self.other.now["settings"].get(PUNCTUATION), True)  # and nothing of it was taken back
        file.write_text(good)
        self.result("syncNow")
        self.until(lambda: self.habit() is True, 40)

    def test_off_and_cleared(self):
        self.both_on()
        self.result("clearSync")
        self.assertEqual(self.devices()["sync"]["state"], "off")
        self.assertEqual(self.site.devices.objects, {})
        self.site.close()
        self.assertFalse(self.call("clearSync")["ok"])


@unittest.skipUnless(PRACTICE, "XSIME_E2E_URL is not set")
class Practice(DevicesTest):
    """The same against the service's own code."""

    def setUp(self):
        super().setUp()
        self.env["RIMES_ACCOUNT_ADDRESS"] = PRACTICE
        self.site = PracticePages()

    def test_all_of_it(self):
        self.sign_in()
        other = self.phone()
        other.sign_in(self.site)
        self.site.call("/local/membership", {"email": self.site.email, "until": "2099-01-01T00:00:00Z"})
        self.result("load")
        other.do("account")
        other, device = self.pair(other)
        self.result("send", text="从电脑到手机 😀", device=device, title="便条")
        other.wait("the text", lambda: other.texts() == ["从电脑到手机 😀"])
        self.becomes("delivered")
        other.do("send 从手机到电脑")
        self.until(lambda: self.received() == ["从手机到电脑"])
        other.do(f"set {PUNCTUATION} on")
        other.do("sync on")
        self.result("setSync", on=True)
        self.is_so(lambda now: now["sync"]["state"] == "upToDate", 40)
        self.until(lambda: self.settings()["inputOptions"].get("builtin:wubi86") == {"ascii_punct": True}, 40)
        self.change(lambda settings: settings["inputOptions"].update({"builtin:wubi86": {"ascii_punct": False}}))
        other.wait("the change", lambda: other.now["settings"].get(PUNCTUATION) is False, 40)
        self.result("remove", device=device)
        other.wait("signed out", lambda: not other.now["signed-in"], 40)


if __name__ == "__main__":
    signal.signal(signal.SIGPIPE, signal.SIG_IGN)
    unittest.main(verbosity=2)
