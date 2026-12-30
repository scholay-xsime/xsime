#!/usr/bin/env python3
"""设置 → 账号 by mouse, with a stand-in for the browser and for the service, and a real keyring.

    dbus-run-session --config-file=../../ime/tests/portal_fixture_bus.conf -- xvfb-run -a -s "-screen 0 1280x900x24" python3 account_window_test.py BUILD [PICTURES]
"""
import configparser
from pathlib import Path
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parents[1] / "tests/helpers"), str(HERE)]
from gi.repository import GLib  # noqa: E402
from real_desktop import CHECKED, SENSITIVE, Desktop, Failure  # noqa: E402
from stand_in_site import PASSWORD, Site  # noqa: E402

APP, WINDOW = "rimes-settings", "^XSIME 设置$"
BUILT_IN = "58494d450a1a4b1d8e00000000000001"


def require(value, message):
    if not value:
        raise Failure(message)


class Account:
    def __init__(self, desk):
        self.desk, self.site = desk, Site()
        desk.env.update(RIMES_ACCOUNT_ADDRESS=self.site.address, RIMES_ACCOUNT=str(next(desk.build.glob("**/rimes-account"))),
                        NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
        # The browser writes down the page it was given. The entry for xsime:// is the one we install.
        applications = desk.root / "data/applications"
        applications.mkdir(parents=True)
        self.page = desk.root / "page"
        browser = desk.root / "browser"
        browser.write_text(f'#!/bin/sh\nprintf %s "$1" > "{self.page}.new" && mv "{self.page}.new" "{self.page}"\n')
        browser.chmod(0o700)
        (applications / "browser.desktop").write_text(f"[Desktop Entry]\nType=Application\nName=Browser\nExec={browser} %u\nMimeType=x-scheme-handler/http;\n")
        entry = HERE.parents[1] / "runtime/ui/org.scholay.rimes.sign-in.desktop"
        (applications / entry.name).write_bytes(entry.read_bytes())
        # What update-desktop-database makes of the two.
        cache = "[MIME Cache]\n"
        for file in applications.glob("*.desktop"):
            fields = configparser.ConfigParser(interpolation=None)
            fields.read(file, encoding="utf-8")
            cache += "".join(f"{kind}={file.name};\n" for kind in fields["Desktop Entry"]["MimeType"].split(";") if kind)
        (applications / "mimeinfo.cache").write_text(cache)

    def keyring(self):
        process = subprocess.Popen(["gnome-keyring-daemon", "--foreground", "--unlock", "--components=secrets"], env=self.desk.env,
                                   stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.desk.processes["keyring"] = process
        process.stdin.write(b"keyring-of-the-test")
        process.stdin.close()
        self.desk.wait(lambda: self.desk.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
                                                       GLib.Variant("(s)", ("org.freedesktop.secrets",)), None, 0, 4000, None), "no keyring")

    def show(self):
        self.desk.start("settings", APP)
        self.desk.activate(self.desk.window(WINDOW))
        self.open()

    def open(self):
        self.desk.click(APP, "账号", "push button")

    def begin(self):
        self.page.unlink(missing_ok=True)
        self.desk.click(APP, "登录或注册…")
        self.desk.shows(APP, "正在等待浏览器里的登录…")
        return self.desk.wait(lambda: self.page.exists() and self.page.read_text(), "the browser was not opened")

    def come_back(self, address):
        """The browser follows the address, and the desktop finds who is there for it."""
        self.desk.start("browser", "gio", "open", address)

    def to_the_end(self):
        """Turns the wheel until the last row is there. The rows of 犀术AI come later than the name."""
        self.desk.shows(APP, "删除我的对话")
        self.desk.wait(lambda: self.desk.look(APP, "注销账号…") or self.desk.point(500, 500, "click", 5), "the end of the page is not reached")

    def saved(self):
        return self.desk.preferences()

    def picture(self, name):
        time.sleep(0.4)
        self.desk.point(5, 5)
        self.desk.picture(name)


def without_a_keyring(account):
    """No keyring: said in words, and the way back works."""
    desk = account.desk
    account.show()
    desk.wait(lambda: any("没有可用的密码库" in text for text in desk.texts(APP)), "nothing is said")
    account.picture("no-keyring")
    require(not desk.look(APP, "登录或注册…"), "a sign-in that cannot be kept is offered")
    account.keyring()
    desk.click(APP, "重试")
    desk.widget(APP, "登录或注册…")
    account.picture("signed-out")


def cancelled(account):
    """The sign-in is given up, and another one can begin."""
    desk = account.desk
    account.begin()
    account.picture("waiting")
    desk.click(APP, "取消")
    desk.widget(APP, "登录或注册…")
    require(not desk.look(APP, "重试"), "giving up is reported as an error")


def signing_in(account):
    """Through the browser and back: the open window shows the account, and 犀术AI is ready."""
    desk = account.desk
    desk.click(APP, "输入法", "push button")  # wherever the window is by then
    account.open()
    page = account.begin()
    desk.click(APP, "外观", "push button")
    account.come_back(account.site.agree(page))
    desk.shows(APP, "reader@example.test")
    desk.shows(APP, "犀术AI")
    require(len(desk.windows(WINDOW)) == 1, "there are two windows")
    desk.wait(lambda: len(desk.pids(APP)) == 1, "the program that brought the answer stays")
    require(len(desk.pids("rimes-account")) == 1, "more than one process holds the account")
    require((account.saved()["activeConnector"], account.saved()["activeProvider"]) == ("openai-compatible", BUILT_IN), "犀术AI is not chosen")
    require(not desk.unnamed(APP), f"buttons without a name: {desk.unnamed(APP)}")
    require("账号 · 账号" not in desk.texts(APP), "the name of the page is there twice")
    everything = " ".join(desk.texts(APP))
    require(not any(word in everything for word in ("购买", "开通", "升级", "续费", "订阅", "兑换")), "a word as of a shop")


def a_new_computer(account):
    """No text plug-in is there yet: the page says so and leads to them, and 犀术AI is in use as soon as one is."""
    desk = account.desk
    desk.shows(APP, "先安装一个 AI 插件，就能在 Buffer 里使用")
    require("正在使用" not in desk.texts(APP), "it is said to be in use, and nothing asks it")
    account.picture("signed-in-new-computer")
    desk.click(APP, "去安装…")
    desk.widget(APP, "安装Polisher", "push button")
    account.picture("plugins")
    desk.plugin("builtin.polisher")
    account.open()
    desk.shows(APP, "正在使用")
    require(account.saved()["plugins"]["builtin.polisher"]["connector"] == "openai-compatible", "the plug-in asks another one")
    account.picture("signed-in")


def a_foreign_address(account):
    """An address that nobody waits for brings the window to the front and leaves its page alone."""
    desk = account.desk
    desk.click(APP, "外观", "push button")
    desk.shows(APP, "主题")
    account.come_back("xsime://sign-in?code=x&state=y")
    desk.wait(lambda: desk.processes["browser"].poll() is not None, "gio does not end")
    desk.never(lambda: "reader@example.test" in desk.texts(APP), 3, "the page was changed")
    require("主题" in desk.texts(APP) and len(desk.windows(WINDOW)) == 1, "the page was changed")
    account.open()
    desk.shows(APP, "reader@example.test")


def the_connector(account):
    """The provider stands in the list, asks for no key, and the settings still save."""
    desk = account.desk
    desk.click(APP, "连接器", "push button")
    desk.shows(APP, "使用登录的账号，不用填 API Key。")
    require(not desk.widget(APP, "移除").state(SENSITIVE), "犀术AI can be removed by hand")
    account.picture("connectors")
    account.open()


def the_switch(account):
    """帮助改进犀术AI is changed by the user alone, and shows what the service holds to."""
    desk = account.desk
    name = "帮助改进犀术AI"
    require("POST /api/account/improve" not in account.site.paths, "the choice was changed by itself")
    for is_on in (False, True):
        require(desk.widget(APP, name).state(CHECKED) != is_on, "the switch shows something else")
        desk.click(APP, name)
        desk.wait(lambda: desk.widget(APP, name).state(CHECKED) == is_on, "the switch does not follow")
        require(account.site.improve is is_on, "the service was not asked")
    require(account.site.paths.count("POST /api/account/improve") == 2, "asked more than once")
    # The switch under the pointer is a new one. A jump and a press in one instant would come before GTK knows.
    desk.point(500, 500)
    time.sleep(0.3)


def the_conversations(account):
    """They are deleted after a question."""
    desk = account.desk
    desk.click(APP, "删除…")
    desk.widget(APP, "取消")
    account.picture("delete-conversations")
    require(account.site.forgotten == 0, "deleted without an answer")
    desk.click(APP, "删除")
    desk.wait(lambda: account.site.forgotten == 1, "not deleted")
    desk.click(APP, "好")


def signing_out(account):
    """Signed out, 犀术AI leaves the list; signing in again works."""
    desk = account.desk
    account.to_the_end()
    account.picture("signed-in-end")
    desk.click(APP, "退出登录…")
    desk.click(APP, "退出登录")
    desk.widget(APP, "登录或注册…")
    desk.wait(lambda: not account.saved()["providers"], "the provider stays")
    account.come_back(account.site.agree(account.begin()))
    desk.shows(APP, "reader@example.test")


def deleting(account):
    """The account goes with the right password only."""
    desk = account.desk
    account.to_the_end()
    for password, is_right in (("wrong", False), (PASSWORD, True)):
        if not is_right:
            desk.click(APP, "注销账号…")
            desk.widget(APP, "永久注销")
        desk.click(APP, "密码", "password text")
        desk.type(password)
        desk.click(APP, "永久注销")
        if not is_right:
            desk.shows(APP, "密码不正确。")
            account.picture("wrong-password")
    desk.shows(APP, "账号已注销")
    require(account.site.deleted, "the service was not asked")
    account.picture("deleted")


def a_server_of_the_users_own(account):
    """服务器地址: an address that cannot be used is said; one that can is where signing in goes, without 犀术AI and members."""
    desk = account.desk
    own = Site()
    desk.shows(APP, "官方服务")
    desk.click(APP, "更改…")
    desk.widget(APP, "使用这个地址")
    account.picture("server-change")
    desk.click(APP, "服务器地址", "text")
    desk.type("http://example.org")
    desk.click(APP, "使用这个地址")
    desk.wait(lambda: any("这个地址不能用" in text for text in desk.texts(APP)), "nothing is said of an address that cannot be used")
    account.picture("server-refused")
    desk.click(APP, "取消")
    desk.shows(APP, "官方服务")

    desk.click(APP, "更改…")
    desk.click(APP, "服务器地址", "text")
    desk.type(own.address)
    desk.click(APP, "使用这个地址")
    shown = own.address.removeprefix("http://")
    desk.shows(APP, shown)
    desk.wait(lambda: any(f"你设置的服务器 {shown}" in text for text in desk.texts(APP)), "the page does not say whose server it is")
    require(not any("犀术AI" in text or "会员" in text for text in desk.texts(APP)), "犀术AI or members on the user's own server")
    account.picture("own-server-signed-out")

    asked = len(account.site.paths)
    page = account.begin()
    require(page.startswith(own.address + "/account/authorize/?"), f"the sign-in went to {page}")
    account.come_back(own.agree(page))
    desk.shows(APP, "reader@example.test")
    desk.shows(APP, "退出登录…")
    require(not any("犀术AI" in text or "会员" in text for text in desk.texts(APP)), "犀术AI or members on the user's own server")
    require(not account.saved()["providers"], "犀术AI is offered by the user's own server")
    require(len(account.site.paths) == asked and not any("/api/ai/" in path for path in own.paths), "犀术AI was asked for")
    account.picture("own-server-signed-in")

    # Whoever is signed in is told what a change does. An empty field is the official service again.
    desk.click(APP, "更改…")
    desk.wait(lambda: any("更换服务器会退出当前账号" in text for text in desk.texts(APP)), "the change is not explained")
    desk.click(APP, "取消")


def main():
    with tempfile.TemporaryDirectory(prefix="xsime-account-window-") as directory:
        desk = Desktop(sys.argv[1], directory, sys.argv[2] if len(sys.argv) > 2 else None)
        try:
            desk.window_manager()
            account = Account(desk)
            for part in (without_a_keyring, cancelled, signing_in, a_new_computer, a_foreign_address, the_connector, the_switch, the_conversations, signing_out, deleting, a_server_of_the_users_own):
                started = time.monotonic()
                try:
                    part(account)
                except Exception:
                    desk.picture(f"failed-{part.__name__}")
                    print(desk.log("settings")[-3000:], account.site.paths[-12:], file=sys.stderr)
                    raise
                print(f"ok: {part.__name__} ({time.monotonic() - started:.1f} s): {part.__doc__}", flush=True)
        finally:
            desk.close()


if __name__ == "__main__":
    main()
