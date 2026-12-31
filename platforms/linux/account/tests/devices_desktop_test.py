#!/usr/bin/env python3
"""Texts between this computer and a phone as a person sends them: real Buffer, Mailbox, Capsule, Fcitx5, keyring and host.

    dbus-run-session --config-file=../../ime/tests/portal_fixture_bus.conf -- xvfb-run -a -s "-screen 0 1280x900x24" python3 devices_desktop_test.py BUILD RIME_DATA [PICTURES]

What a phone sends waits in Mailbox: the host holds only what was typed or put there by hand.
"""
import json
import os
from pathlib import Path
import signal
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / "ime/tests/e2e")]
from account_buffer_test import LABEL, says, typed  # noqa: E402
from account_window_test import APP, require  # noqa: E402
from buffer_windows import AI, GENERATE, PASTE, SEND, UI, WINDOW, Session  # noqa: E402
from devices_window_test import PHONE, SECOND, Devices  # noqa: E402
from real_desktop import ScreenSaver  # noqa: E402

TO_PHONE = "发送到手机"
MAILBOX, CAPSULE = "rimes-mailbox", "rimes-capsule"
TOAST = "打开信箱查看新消息"


def got(phone, text):
    phone.wait("the text", lambda: text in phone.texts())


def told(desk, program, text, seconds=12):
    desk.wait(lambda: any(text in one for one in desk.texts(program)), lambda: f"{text} is not said: {desk.texts(program)}", seconds)


def no_phone(desk, account):
    """Before a phone is paired there is no button for it, and no process for the account."""
    typed(desk)
    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    desk.never(lambda: desk.look(UI, TO_PHONE), 1, "a phone is offered")
    require(not desk.pids("rimes-account"), "the Buffer started the account")
    desk.click(UI, SEND)
    desk.gone()


def an_open_mailbox(desk, account):
    """Mailbox is open before there is any phone. Its text has no title."""
    message = {"id": "00000000-0000-4000-8000-00000000000a", "role": "inbound", "kind": "content", "author": "别处", "body": "没有标题的一段话", "format": "plain", "createdAt": 721692800}
    thread = {"id": "00000000-0000-4000-8000-00000000000b", "sequence": 1, "unread": True, "createdAt": 721692800, "updatedAt": 721692800, "messages": [message],
              "review": {"messageID": message["id"], "state": "pending"},
              "source": {"kind": "http", "displayName": "别处", "identifier": "别处", "replyCapability": "localNotesOnly"}}
    folder = desk.user / "mailbox"
    folder.mkdir(mode=0o700, exist_ok=True)
    (folder / "mailbox.json").write_text(json.dumps({"schemaVersion": 1, "nextSequence": 2, "threads": [thread]}))
    (folder / "mailbox.json").chmod(0o600)
    desk.run("rimes-launch", "mailbox")
    desk.window("^信箱$")
    if not desk.look(MAILBOX, "复制"):
        desk.click(MAILBOX, "没有标题的一段话", None)
    desk.widget(MAILBOX, "复制")
    require(not desk.look(MAILBOX, TO_PHONE), "a phone is offered")


def the_first_phone(desk, account):
    """The open Mailbox offers the phone as soon as it is paired, also for a text without a title."""
    [phone] = account.phones
    [mailbox] = desk.pids(MAILBOX)
    desk.activate(desk.window("^信箱$"))
    desk.click(MAILBOX, TO_PHONE)
    got(phone, "没有标题的一段话")
    require(desk.pids(MAILBOX) == [mailbox], "Mailbox had to be started again")


def a_conversation(desk, account):
    """The answer of a chat, which has no title either, goes to the phone as one of an AI."""
    [phone] = account.phones
    [mailbox] = desk.pids(MAILBOX)
    account.site.answers.append(says("对话里的", "回答。"))
    desk.click(MAILBOX, "对话")
    desk.click(MAILBOX, "Codex CLI · 默认模型", None)
    desk.click(MAILBOX, "犀术AI", "menu item")
    desk.click(MAILBOX, "消息输入框", "text")
    desk.type("hello")
    desk.click(MAILBOX, "发送")
    desk.shows(MAILBOX, LABEL)
    desk.picture("mailbox-conversation")
    desk.click(MAILBOX, TO_PHONE)
    got(phone, "对话里的回答。")
    require(any(LABEL in one.get("title", "") for one in phone.now["texts"] if one["text"] == "对话里的回答。"), f"the label is lost: {phone.now['texts']}")
    require(desk.pids(MAILBOX) == [mailbox], "Mailbox had to be started again")
    desk.click(MAILBOX, "收件")
    desk.key("Escape")
    (desk.user / "mailbox/mailbox.json").unlink()
    os.kill(mailbox, signal.SIGKILL)
    desk.activate(desk.host_window)


def pairing(desk, account):
    """Signed in and paired in the settings window."""
    account.keyring()
    account.show()
    account.come_back(account.site.agree(account.begin()))
    desk.shows(APP, "reader@example.test")
    account.go("我的设备")
    account.pair(account.phone())
    desk.stop("settings")
    desk.activate(desk.host_window)


def from_the_buffer(desk, account):
    """One click sends the text to the phone. It stays in the Buffer, and the host gets nothing."""
    [phone] = account.phones
    before, focus = desk.text(), desk.focus()
    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    desk.click(UI, TO_PHONE)
    got(phone, "你好")
    told(desk, UI, "已")
    desk.picture("buffer-to-phone")
    require("你好" in desk.texts(UI) and desk.text() == before, "the text left the Buffer")
    desk.never(lambda: phone.texts().count("你好") > 1, 1, "it was sent twice")
    desk.named()
    desk.unmoved(focus)
    desk.click(UI, SEND)
    desk.holds(before + "你好")
    desk.gone()


def an_answer(desk, account):
    """An answer of 犀术AI goes as a whole, and the phone is told that an AI wrote it."""
    [phone] = account.phones
    desk.plugin(AI)
    account.site.answers.append(says("第一段。", "第二段。"))
    desk.open()
    desk.clipboard("请润色这句话")
    desk.click(UI, PASTE)
    desk.shows(UI, "请润色这句话")
    desk.choose("AI API")
    desk.resume()
    desk.click(UI, GENERATE)
    desk.shows(UI, "第二段。")
    desk.click(UI, TO_PHONE)
    phone.wait("the answer", lambda: any("第一段。" in text and "第二段。" in text for text in phone.texts()))
    require(any(LABEL in one.get("title", "") for one in phone.now["texts"]), f"the label is lost: {phone.now['texts']}")
    desk.choose("Default")
    before = desk.text()
    desk.click(UI, SEND)
    desk.holds(before + "请润色这句话")
    desk.gone()


def received(desk, account):
    """A text from the phone is announced and waits in Mailbox. It is not typed by itself."""
    [phone] = account.phones
    before, focus = desk.text(), desk.focus()
    phone.do("send 从手机来的一句话")
    toast = desk.widget(MAILBOX, TOAST)
    require(toast.get("Description") == f"收到来自“{PHONE}”的文字 · 点击查看", f"the notice says {toast.get('Description')}")
    desk.picture("mailbox-toast")
    desk.unmoved(focus)
    typed(desk)
    desk.never(lambda: "从手机" in desk.text(), 1, "it was typed by itself")
    require(desk.text() == before + "你好", "typing was disturbed")
    desk.click(MAILBOX, TOAST)
    desk.shows(MAILBOX, f"{PHONE} · 待处理")
    [thread] = json.loads((desk.user / "mailbox/mailbox.json").read_text())["threads"]
    require([one["body"] for one in thread["messages"]] == ["从手机来的一句话"], "Mailbox holds another text")
    require(not desk.look(MAILBOX, TO_PHONE), "it is offered to the phone that sent it")
    desk.picture("mailbox-received")


def from_mailbox(desk, account):
    """With a second phone, the text of the first can go on to it."""
    account.show()
    account.go("我的设备")
    second = account.phone(SECOND)
    account.pair(second)
    account.picture("devices-two-phones")
    desk.stop("settings")
    desk.activate(desk.window("^信箱$"))
    desk.click(MAILBOX, TO_PHONE)
    got(second, "从手机来的一句话")
    told(desk, MAILBOX, "已")
    require("从手机来的一句话" not in account.phones[0].texts(), "it went back")
    desk.picture("mailbox-to-phone")
    desk.key("Escape")
    desk.activate(desk.host_window)


def the_phone_page(desk, account):
    """手机 in 信箱: of two phones the chosen one gets what is written there, and the text of the Buffer on one press."""
    first, second = account.phones
    desk.wait(lambda: json.loads(desk.run("rimes-launch", "mailbox"))["ok"], "信箱 was refused")
    mailbox = desk.window("^信箱$")
    desk.wait(lambda: desk.focus()[1] == mailbox, "信箱 is not in front")
    desk.click(MAILBOX, "手机", "push button")
    desk.widget(MAILBOX, f"已选：{PHONE}", "push button")
    desk.click(MAILBOX, SECOND, "push button")
    desk.widget(MAILBOX, f"已选：{SECOND}", "push button")
    desk.click(MAILBOX, "发给手机的文字", "text")
    desk.clipboard("写给旧手机的一句")
    desk.key("ctrl+v")
    desk.click(MAILBOX, "发送")
    got(second, "写给旧手机的一句")
    told(desk, MAILBOX, "已")
    require("写给旧手机的一句" not in first.texts(), "the other phone got it too")
    desk.picture("mailbox-phone-page")
    # What waits in the Buffer comes into the field by one press, and stays in the Buffer.
    desk.activate(desk.host_window)
    before = desk.text()
    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    desk.activate(mailbox)
    desk.click(MAILBOX, "取用缓冲区文字")
    told(desk, MAILBOX, "已取用缓冲区文字")
    desk.click(MAILBOX, "发送")
    got(second, "你好")
    require("你好" in desk.texts(UI), "the text left the Buffer")
    desk.picture("mailbox-phone-page-buffer")
    [inbox] = [node for node in desk.look(MAILBOX, role="push button") if node.name.startswith("收件")]
    desk.click(MAILBOX, inbox.name, "push button")
    desk.key("Escape")
    # The Buffer paused when another window got the keys; its shortcut takes them back.
    desk.activate(desk.host_window)
    desk.key("alt+shift+b")
    desk.wait(lambda: not desk.windows(WINDOW) or "已暂停" not in desk.texts(UI), "the Buffer stays paused")
    if not desk.windows(WINDOW):
        desk.open()
    desk.click(UI, SEND)
    desk.holds(before + "你好")
    desk.gone()


def from_capsule(desk, account):
    """The menu of a copied text names both phones."""
    for name in ("temporary", "notes"):
        desk.plugin(f"builtin.capsule.{name}")
    desk.change(plugins={**desk.preferences()["plugins"], "builtin.capsule.temporary": {"captureEnabled": True}})
    first, second = account.phones
    desk.run("rimes-launch", "capsule")
    desk.window("^XSIME 胶囊$")
    desk.click(CAPSULE, "剪贴板")
    desk.clipboard("复制过的一段话")
    desk.wait(lambda: any("复制过的一段话" in text for text in desk.texts(CAPSULE)), lambda: f"the copy is not there: {desk.texts(CAPSULE)}")
    desk.click(CAPSULE, "更多操作")
    desk.click(CAPSULE, TO_PHONE, ("menu", "menu item"))
    desk.widget(CAPSULE, SECOND, "menu item")
    desk.picture("capsule-menu")
    desk.click(CAPSULE, SECOND, "menu item")
    got(second, "复制过的一段话")
    told(desk, CAPSULE, "已")
    desk.picture("capsule-to-phone")
    require("复制过的一段话" not in first.texts(), "the other phone got it too")
    desk.click(CAPSULE, "关闭胶囊")
    desk.activate(desk.host_window)


def a_phone_that_is_off(desk, account):
    """It gets the text when it is back; the window says so and does not wait."""
    second = account.phones[1]
    second.stop()
    desk.open()
    desk.word("shijie")
    desk.shows(UI, "世界")
    desk.click(UI, TO_PHONE)
    desk.click(UI, SECOND, "menu item")
    told(desk, UI, "已发出")
    desk.picture("buffer-phone-off")
    second.start()
    got(second, "世界")
    desk.key("Escape")
    desk.gone()


def offline(desk, account):
    """Without the service the window says what becomes of the text, and typing is as fast as ever."""
    account.site.close()
    desk.open()
    desk.click(UI, TO_PHONE)
    desk.click(UI, PHONE, "menu item")
    typed_at = time.monotonic()
    desk.word()
    desk.shows(UI, "你好", 2)
    require(time.monotonic() - typed_at < 3, "typing waits for the service")
    desk.wait(lambda: any("网" in one or "连" in one for one in desk.texts(UI)), lambda: f"nothing is said: {desk.texts(UI)}", 40)
    desk.picture("buffer-offline-phone")
    desk.key("Escape")
    desk.gone()
    typed(desk)
    account.site.open()


def log_in_again(desk):
    desk.leave()
    desk.stop("fcitx5")
    (desk.root / "fcitx5.log").unlink()
    desk.fcitx(desk.shared)
    desk.host()


def after_a_restart(desk, account):
    """Texts come without any window: Fcitx5 starts the process, and does not wait for it."""
    for program in ("rimes-account", MAILBOX, UI):
        for pid in desk.pids(program):
            os.kill(pid, signal.SIGKILL)
    log_in_again(desk)
    typed(desk)
    desk.wait(lambda: desk.pids("rimes-account"), "nobody waits for texts")
    require(len(desk.pids("rimes-account")) == 1, "more than one process holds the account")
    account.phones[0].do("rename 放在客厅沙发旁边那台很久没有换过的旧手机")
    account.phones[0].do("send 重启后的一句话")
    x, _y, width, _height = desk.widget(MAILBOX, TOAST).box
    require(x + width <= 1280 - 16, f"the notice leaves the screen: {x} + {width}")
    desk.picture("mailbox-toast-long-name")
    require("重启后" not in desk.text(), "it was typed by itself")


def locked_keyring(desk, account):
    """A keyring that is gone at the start is no reason for typing to wait."""
    desk.stop("keyring")
    for pid in desk.pids("rimes-account"):
        os.kill(pid, signal.SIGKILL)
    log_in_again(desk)
    typed(desk)
    typed(desk)


def main():
    with tempfile.TemporaryDirectory(prefix="xsime-devices-desktop-") as directory:
        desk = Session(sys.argv[1], directory, sys.argv[3] if len(sys.argv) > 3 else None)
        account = None
        try:
            desk.window_manager()
            desk.saver = ScreenSaver(os.environ["DBUS_SESSION_BUS_ADDRESS"])
            account = Devices(desk)
            desk.shared = Path(sys.argv[2]).resolve()
            desk.fcitx(desk.shared)
            desk.host()
            desk.plugin("builtin.mailbox.inbox")
            desk.plugin("builtin.mailbox.chat")
            for part in (no_phone, an_open_mailbox, pairing, the_first_phone, a_conversation, from_the_buffer, an_answer, received, from_mailbox, the_phone_page, from_capsule, a_phone_that_is_off, offline,
                         after_a_restart, locked_keyring):
                started = time.monotonic()
                try:
                    part(desk, account)
                except (Exception, SystemExit):
                    desk.picture(f"failed-{part.__name__}")
                    print(*desk.log("fcitx5").splitlines()[-15:], sep="\n", file=sys.stderr)
                    raise
                print(f"ok: {part.__name__} ({time.monotonic() - started:.1f} s): {part.__doc__}", flush=True)
        finally:
            if account:
                account.end()
            desk.close()


if __name__ == "__main__":
    main()
