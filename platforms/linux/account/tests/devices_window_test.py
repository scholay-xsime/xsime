#!/usr/bin/env python3
"""设置 → 账号 → 我的设备 and 设置同步 by mouse. The phone reads the QR code from the screen.

    dbus-run-session --config-file=../../ime/tests/portal_fixture_bus.conf -- xvfb-run -a -s "-screen 0 1280x900x24" python3 devices_window_test.py BUILD [PICTURES]

The service is the stand-in of the other tests, and the phone is xsime-service-device, another client of ServiceCore.
"""
from pathlib import Path
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[3] / "Shared/ServiceCore/tools")]
from account_window_test import APP, WINDOW, Account, require  # noqa: E402
import qr_reader  # noqa: E402
from real_desktop import CHECKED, SENSITIVE, Desktop  # noqa: E402
from stand_in_site import MEMBER  # noqa: E402
from two_devices import Device  # noqa: E402

PHONE, SECOND = "口袋里的手机", "旧手机"
MEMBERS_ONLY = "这是会员功能。"
SYNC = "在我的设备之间同步设置"


class Devices(Account):
    def __init__(self, desk):
        super().__init__(desk)
        self.phones = []

    def phone(self, name=PHONE, address=None, pages=None):
        tool = next(self.desk.build.glob("**/xsime-service-device"))
        phone = Device(str(tool), address or self.site.address, str(self.desk.root / f"phone-{len(self.phones)}"), "android", name)
        self.phones.append(phone)
        phone.sign_in(pages or self.site)
        return phone

    def end(self):
        for phone in self.phones:
            if phone.process.poll() is None:
                phone.process.kill()
            phone.process.wait()

    def becomes(self, membership):
        """What the service says of the account is asked again after a minute, or by a new process."""
        self.site.membership = membership
        self.desk.stop("settings")
        for pid in self.desk.pids("rimes-account"):
            self.desk.run("kill", "-9", pid)
        self.show()

    def go(self, page):
        self.desk.click(APP, page, "push button")
        time.sleep(0.2)

    def says(self, text, seconds=15):
        self.desk.wait(lambda: any(text in one for one in self.desk.texts(APP)), lambda: f"{text} is not said: {self.desk.texts(APP)}", seconds)

    def code(self):
        """What a phone sees when it looks at the screen."""
        picture = self.desk.root / "seen"
        kept, self.desk.output = self.desk.output, picture
        try:
            self.desk.widget(APP, "配对二维码", "image")
            self.desk.point(5, 5)
            time.sleep(0.3)
            self.desk.picture("screen")
        finally:
            self.desk.output = kept
        return qr_reader.read_picture(picture / "screen.png")

    def pair(self, phone, picture=None):
        desk = self.desk
        desk.click(APP, "显示二维码…")
        if picture:
            desk.widget(APP, "配对二维码", "image")
            self.picture(picture)
        phone.do("scan " + self.code())
        self.says(f"允许“{phone.name}”")
        desk.click(APP, "允许")
        self.says(f"已和“{phone.name}”配对")
        phone.wait("paired", lambda: phone.now["pairing"]["state"] == "paired")
        desk.click(APP, "好")


def signed_out(account):
    """Without an account both pages say so, and offer the way to it."""
    desk = account.desk
    account.keyring()
    account.show()
    desk.widget(APP, "登录或注册…")
    for page in ("我的设备", "设置同步"):
        account.go(page)
        account.says("登录")
        require(not desk.look(APP, "显示二维码…") and not desk.look(APP, SYNC), "something is offered that does nothing")
        account.picture("devices-signed-out" if page == "我的设备" else "sync-signed-out")
    require(not (desk.user / "service/devices").exists(), "looking at the page made a device of this computer")
    account.open()
    account.come_back(account.site.agree(account.begin()))
    desk.shows(APP, "reader@example.test")


def not_a_member(account):
    """Said in one sentence, as nothing that could be bought; nothing can be pressed that would fail."""
    desk = account.desk
    account.becomes(None)
    account.go("我的设备")
    account.says(MEMBERS_ONLY)
    require(not desk.widget(APP, "显示二维码…").state(SENSITIVE), "pairing is offered")
    account.picture("devices-not-a-member")
    account.go("设置同步")
    account.says(MEMBERS_ONLY)
    require(not desk.widget(APP, SYNC).state(SENSITIVE), "the switch is offered")
    everything = " ".join(desk.texts(APP))
    require(not any(word in everything for word in ("购买", "开通", "升级", "续费", "订阅", "兑换")), "a word as of a shop")
    account.picture("sync-not-a-member")
    account.becomes(MEMBER)
    account.go("我的设备")
    desk.wait(lambda: desk.widget(APP, "显示二维码…").state(SENSITIVE), "a member cannot pair")


def a_name(account):
    """The name that the other devices show is the user's."""
    desk = account.desk
    desk.click(APP, "改名…")
    desk.widget(APP, "保存")
    account.picture("rename")
    desk.key("ctrl+a")
    desk.type("Study desk")
    desk.click(APP, "保存")
    desk.shows(APP, "Study desk")


def out_of_sight(account):
    """A code that is not on the screen lets nobody in: on another page, with the window minimised or on another workspace. A question ends, too."""
    desk = account.desk
    phone = account.phone()
    window = desk.window(WINDOW)

    def shown():
        desk.click(APP, "显示二维码…")
        return account.code()

    def minimised():
        desk.run("xdotool", "windowminimize", window)
        desk.wait(lambda: not desk.windows(WINDOW), "the window is still there")
        time.sleep(1)

    code = shown()
    account.go("设置同步")
    time.sleep(1)
    phone.do("scan " + code)
    time.sleep(2)
    account.go("我的设备")
    desk.widget(APP, "显示二维码…")
    require(not any("允许" in text for text in desk.texts(APP)), "the phone is asked for")
    code = shown()
    minimised()
    phone.do("scan " + code)
    time.sleep(2)
    desk.activate(window)
    desk.widget(APP, "显示二维码…")
    require(not any("允许" in text for text in desk.texts(APP)), "the phone is asked for")
    code = shown()
    desk.run("xdotool", "set_num_desktops", 2)
    desk.run("xdotool", "set_desktop", 1)
    time.sleep(2)
    phone.do("scan " + code)
    time.sleep(2)
    desk.run("xdotool", "set_desktop", 0)
    desk.activate(window)
    desk.widget(APP, "显示二维码…")
    require(not any("允许" in text for text in desk.texts(APP)), "the phone is asked for")
    phone.do("scan " + shown())
    account.says(f"允许“{PHONE}”")
    minimised()
    phone.wait("refused", lambda: phone.now["pairing"]["state"] == "failed")
    desk.activate(window)
    desk.widget(APP, "显示二维码…")
    require(not desk.look(APP, "允许"), "the question is still there")


def pairing(account):
    """The phone reads the code from the screen. 允许 is no answer to a key or to a hasty click."""
    desk = account.desk
    phone = account.phones[0]
    desk.click(APP, "显示二维码…")
    account.says("还有 ")
    account.picture("pairing-code")
    phone.do("scan " + account.code())
    account.says(f"允许“{PHONE}”")
    require(not desk.widget(APP, "允许").state(SENSITIVE), "允许 can be pressed at once")
    desk.key("Return")
    desk.never(lambda: phone.now["pairing"]["state"] == "paired", 0.5, "a key allowed it")
    account.picture("pairing-question")
    desk.click(APP, "不允许")
    desk.widget(APP, "显示二维码…")
    phone.wait("refused", lambda: phone.now["pairing"]["state"] == "failed")
    require(phone.now["pairing"]["error"] == "电脑上选择了不允许。", "the phone says something else")
    account.pair(phone)
    desk.shows(APP, PHONE)
    require(not desk.unnamed(APP), f"buttons without a name: {desk.unnamed(APP)}")
    account.picture("devices-paired")


def waiting(account):
    """收件 is off: the page says in one line that a text is waiting, and no longer once it has come."""
    desk, phone = account.desk, account.phones[0]
    desk.plugin("builtin.mailbox.inbox", False)
    phone.do("send 等着的一句话")
    account.says("“收件”关着，有新的文字在等")
    account.picture("text-waiting")
    desk.plugin("builtin.mailbox.inbox")
    desk.wait(lambda: not any("在等" in text for text in desk.texts(APP)), "it is still said", 40)
    require("等着的一句话" in (desk.user / "mailbox/mailbox.json").read_text(), "the text did not come")


def syncing(account):
    """The switch is off until the user turns it, follows, and a change of the phone's arrives in the settings."""
    desk, phone = account.desk, account.phones[0]
    account.go("设置同步")
    require(not desk.widget(APP, SYNC).state(CHECKED), "it is on by itself")
    account.picture("sync-off")
    desk.click(APP, SYNC)
    desk.wait(lambda: desk.widget(APP, SYNC).state(CHECKED), "the switch does not follow")
    account.says("已同步")
    phone.do("sync on")
    phone.wait("in step", lambda: phone.now["sync"]["state"] == "up-to-date")
    phone.do("set translation/speak on")
    desk.wait(lambda: desk.preferences()["plugins"].get("builtin.apple-translation", {}).get("speech") is True, "the change did not arrive", 40)
    account.picture("sync-on")
    desk.click(APP, "清空…")
    desk.widget(APP, "清空")
    account.picture("sync-clear")
    desk.click(APP, "清空")
    account.says("已清空服务器上的设置")
    require(not account.site.devices.objects, "the service still has them")
    desk.click(APP, "好")
    desk.wait(lambda: not desk.widget(APP, SYNC).state(CHECKED), "it is still on")


def removing(account):
    """Asked first. The phone is off the list, and its texts no longer come."""
    desk, phone = account.desk, account.phones[0]
    account.go("我的设备")
    desk.click(APP, "移除…")
    desk.widget(APP, "移除")
    account.picture("remove")
    desk.click(APP, "取消")
    desk.shows(APP, PHONE)
    desk.click(APP, "移除…")
    desk.click(APP, "移除")
    desk.wait(lambda: PHONE not in desk.texts(APP), "it is still there")
    phone.wait("signed out", lambda: not phone.now["signed-in"])


def helper_gone(account):
    """The process that holds the account is killed: the page finds the next one."""
    desk = account.desk
    [pid] = desk.pids("rimes-account")
    desk.run("kill", "-9", pid)
    desk.wait(lambda: desk.pids("rimes-account") not in ([], [pid]), "nobody holds the account")
    desk.shows(APP, "Study desk")
    account.pair(account.phone(SECOND))
    desk.shows(APP, SECOND)


def signing_out(account):
    """What signing out means for the devices is said before; after it both pages are empty."""
    desk = account.desk
    account.open()
    account.go("账号")
    account.to_the_end()
    desk.click(APP, "退出登录…")
    account.says("配对")
    account.picture("sign-out")
    desk.click(APP, "退出登录")
    desk.widget(APP, "登录或注册…")
    account.go("我的设备")
    desk.wait(lambda: SECOND not in desk.texts(APP), "a device of the account is still there")


def main():
    with tempfile.TemporaryDirectory(prefix="xsime-devices-window-") as directory:
        desk = Desktop(sys.argv[1], directory, sys.argv[2] if len(sys.argv) > 2 else None)
        account = None
        try:
            desk.window_manager()
            account = Devices(desk)
            for part in (signed_out, not_a_member, a_name, out_of_sight, pairing, waiting, syncing, removing, helper_gone, signing_out):
                started = time.monotonic()
                try:
                    part(account)
                except (Exception, SystemExit):
                    desk.picture(f"failed-{part.__name__}")
                    print(desk.log("settings")[-3000:], account.site.paths[-12:], file=sys.stderr)
                    raise
                print(f"ok: {part.__name__} ({time.monotonic() - started:.1f} s): {part.__doc__}", flush=True)
        finally:
            if account:
                account.end()
            desk.close()


if __name__ == "__main__":
    main()
