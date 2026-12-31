#!/usr/bin/env python3
"""The Buffer as a person uses it: real window, real Fcitx5 and Rime, a real host.

    dbus-run-session --config-file=platforms/linux/ime/tests/portal_fixture_bus.conf -- \\
        xvfb-run -a python3 buffer_windows.py BUILD RIME_DATA [--pictures DIR] [PART...]

Every part starts with a click or a key in a window and ends with text in the
host window. The AI service is a local one that answers what the part tells it.
"""
import argparse
import http.server
import json
import os
from pathlib import Path
import secrets
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback

from gi.repository import Gio, GLib

E2E = Path(__file__).resolve().parent
sys.path[:0] = [str(E2E.parents[2] / "tests/helpers"), str(E2E.parents[2] / "runtime/tests")]
import ai_http_fixture  # noqa: E402
from real_desktop import Desktop, Failure, ScreenSaver  # noqa: E402

UI, HOST = "rimes-buffer", "rimes-gtk-host"
WINDOW = "^XSIME 缓冲区$"
AI, STREAM = "builtin.openai-compatible", "builtin.stream-input"
SEND, COPY, EDIT, PASTE, GENERATE, STOP = "发送下一块", "复制结果", "返回编辑", "导入剪贴板", "生成结果", "停止生成"


def require(value, message):
    if not value:
        raise Failure(message)


class Service(http.server.ThreadingHTTPServer):
    """The fixture of the other AI tests on one address; `route` says how it answers."""

    def __init__(self):
        service = self

        class Handler(ai_http_fixture.Handler):
            def do_POST(self):
                if service.route in ("fragmented", "auth"):
                    self.path = f"/{service.route}/chat/completions"
                    return super().do_POST()
                request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                question = request["messages"][1]["content"]
                service.questions.append(question)
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream; charset=utf-8")
                self.end_headers()
                try:
                    until = time.monotonic() + 20
                    while not service.answer_now.is_set() and time.monotonic() < until:
                        self.wfile.write(b": waiting\n\n")
                        self.wfile.flush()
                        time.sleep(0.03)
                    blocks = [{"text": text, "title": None} for text in service.readings(question)]
                    self.wfile.write(ai_http_fixture.event(json.dumps({"blocks": blocks}, ensure_ascii=False)))
                    self.wfile.write(b"data: [DONE]\n\n")
                except (BrokenPipeError, ConnectionResetError):
                    service.closed += 1

        super().__init__(("127.0.0.1", 0), Handler)
        ai_http_fixture.configure(self)
        self.answer_now = threading.Event()
        self.readings = lambda question: ["回答"]
        self.reset()
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def reset(self):
        self.route, self.questions, self.closed = "fragmented", [], 0
        self.answer_now.set()

    def end(self):
        self.answer_now.set()
        self.shutdown()
        self.server_close()


class Session(Desktop):
    def host(self, name="host", *more):
        """A new host window with the keyboard; its text is in a file."""
        self.leave()
        self.saver.lock(False)
        self.state = self.root / f"{name}.txt"
        for old in self.root.glob(f"{name}.txt*"):
            old.unlink()
        before = self.log("fcitx5").count("] activate token=")
        self.start(name, self.build / "rimes-gtk-host", self.state, 600000, *more, GTK_IM_MODULE="fcitx")
        self.host_window = self.window("^RIMES GTK host$")
        self.activate(self.host_window)
        self.wait(lambda: self.log("fcitx5").count("] activate token=") > before, "the host did not reach Fcitx5")
        self.wait(lambda: self.run("fcitx5-remote", "-n") == "rimes", "XSIME is not the input method")

    def leave(self):
        """Close the host of the part before, and with it the Buffer."""
        for name in ("host", "later"):
            if name in self.processes:
                self.stop(name)
        self.wait(lambda: not self.windows("^RIMES GTK host$"), "the old host stays")

    def text(self):
        # The host may be writing it just now: then there is no text yet.
        return self.state.read_text().rstrip("\n").partition("\t")[2]

    def field(self, name):
        path = Path(f"{self.state}.{name}")
        return path.read_text().rstrip("\n") if path.exists() else ""

    def holds(self, text):
        self.wait(lambda: self.text() == text, lambda: f"the host holds {self.text()!r}, not {text!r}")

    def word(self, letters="nihao"):
        self.type(letters)
        self.key("space")

    def open(self):
        self.key("alt+shift+b")
        return self.window(WINDOW)

    def gone(self):
        self.wait(lambda: not self.windows(WINDOW), "the Buffer window stays open")

    def choose(self, title):
        """The function menu of the Buffer."""
        self.click(UI, self.selected())
        self.click(UI, title, "menu item")
        self.wait(lambda: self.selected() == f"{title}  ⌄", f"{title} was not selected")

    def leave_plugin(self):
        if not self.windows(WINDOW):
            self.open()
        self.choose("Default")
        self.key("Escape")
        self.gone()

    def selected(self):
        return next((text for text in self.texts(UI) if text.endswith("⌄")), "")

    def configure(self, service=None, **values):
        if service:
            provider = {"id": secrets.token_hex(16), "revision": 1, "name": "Loopback fixture", "documentationURL": "",
                        "baseURL": f"http://127.0.0.1:{service.server_port}", "model": "fixture-model", "credential": secrets.token_hex(16)}
            credentials = self.user / "configuration/credentials"
            credential = credentials / f"{provider['id']}.{provider['credential']}"
            credential.write_text("fixture-credential")
            credential.chmod(0o600)
            values.update(providers=[provider], activeProvider=provider["id"])
        self.change(**values)

    def clipboard(self, text=None):
        """The X clipboard, read or set by another program."""
        if text is None:
            return self.run(sys.executable, "-c", READ)
        if "clipboard" in self.processes:
            self.stop("clipboard")
        self.start("clipboard", sys.executable, "-c", OWN, text)
        self.wait(lambda: self.clipboard() == text, "the clipboard was not set")

    def named(self):
        nameless = self.unnamed(UI)
        require(not nameless, f"buttons without a name: {nameless}")

    def resume(self):
        """After a menu: does the Buffer still get the keys?"""
        self.settled()
        require("已暂停" not in self.texts(UI), "the Buffer is paused after its own menu")

    def settled(self):
        """The window shows what the last press left, or has closed."""
        last = [None]

        def same():
            now = self.texts(UI)
            still, last[0] = now == last[0], now
            return still
        self.wait(same, "the Buffer window does not come to rest")

    def unmoved(self, before):
        require(self.focus() == before, "the Buffer took the focus from the host")


READ = ("import gi; gi.require_version('Gtk','3.0'); from gi.repository import Gtk, Gdk; Gtk.init([]);"
        "print(Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_for_text() or '', end='')")
OWN = ("import sys, gi; gi.require_version('Gtk','3.0'); from gi.repository import Gtk, Gdk; Gtk.init([]);"
       "Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text(sys.argv[1], -1); Gtk.main()")


def typing(desk, _service):
    """Type into the Buffer, press the paper plane, and the text is in the host."""
    desk.host()
    before = desk.focus()
    desk.open()
    desk.unmoved(before)
    desk.word()
    desk.shows(UI, "你好")
    desk.word("shijie")
    desk.shows(UI, "世界")
    desk.named()
    require(desk.text() == "", "the host got the text before it was sent")
    desk.click(UI, SEND)
    desk.holds("你好")
    desk.unmoved(before)
    require("世界" in desk.texts(UI) and "你好" not in desk.texts(UI), "not exactly one block was sent")
    desk.click(UI, SEND)
    desk.holds("你好世界")
    desk.gone()
    desk.unmoved(before)
    desk.word()
    desk.holds("你好世界你好")


def generation(desk, service):
    """Choose AI API in the menu, generate, copy, go back to editing, generate again and send."""
    desk.plugin(AI)
    desk.configure(service)
    desk.host()
    before = desk.focus()
    desk.open()
    desk.clipboard("原文🙂")
    desk.click(UI, PASTE)
    desk.shows(UI, "原文🙂")
    desk.choose("AI API")
    desk.unmoved(before)
    desk.resume()
    desk.click(UI, GENERATE)
    desk.shows(UI, "第二段。")
    require("原文🙂" in desk.texts(UI) and "内容由 AI 生成" in desk.texts(UI), "the source or the AI label is missing")
    desk.named()
    desk.click(UI, COPY)
    answer = "First 🙂.第二段。"
    desk.wait(lambda: desk.clipboard() == answer, lambda: f"the clipboard holds {desk.clipboard()!r}")
    desk.click(UI, EDIT)
    desk.wait(lambda: "第二段。" not in desk.texts(UI), "the answer is still there")
    require("原文🙂" in desk.texts(UI) and desk.text() == "", "going back lost the source or sent something")
    desk.click(UI, GENERATE)
    desk.shows(UI, "第二段。")
    while desk.windows(WINDOW):
        length = len(desk.text())
        desk.click(UI, SEND)
        desk.wait(lambda: len(desk.text()) > length, "the paper plane sent nothing")
        desk.settled()
    desk.holds(answer)
    desk.unmoved(before)
    desk.leave_plugin()


def errors(desk, service):
    """A refusal and a dead service are named in the window; typing goes on while a slow one runs."""
    desk.plugin(AI)
    desk.configure(service)
    desk.host()
    desk.open()
    desk.choose("AI API")
    desk.resume()
    desk.clipboard("原文🙂")
    desk.click(UI, PASTE)
    service.route = "auth"
    desk.click(UI, GENERATE)
    desk.shows(UI, "API 鉴权失败，请检查密钥")
    require("原文🙂" in desk.texts(UI), "a refusal lost the source")
    service.route = "slow"
    service.answer_now.clear()
    desk.click(UI, GENERATE)
    desk.wait(lambda: service.questions, "the service was not asked")
    desk.widget(UI, STOP)
    desk.word()
    desk.shows(UI, "你好", 3)
    desk.wait(lambda: service.closed, "the question for the older text goes on")
    desk.click(UI, GENERATE)
    desk.wait(lambda: len(service.questions) == 2, "the service was not asked again")
    desk.key("Escape")
    desk.gone()
    desk.word()
    desk.holds("你好")
    service.answer_now.set()
    provider = {**desk.preferences()["providers"][0], "baseURL": "http://127.0.0.1:9"}
    desk.change(providers=[provider])
    desk.open()
    desk.click(UI, GENERATE)
    desk.shows(UI, "无法连接 API，请检查网络和服务地址")
    require("回答" not in desk.texts(UI), "a late answer came back")
    desk.choose("Default")
    desk.click(UI, SEND)
    desk.holds("你好原文🙂")
    desk.click(UI, SEND)
    desk.holds("你好原文🙂你好")
    desk.gone()


def killed(desk, _service):
    """The Buffer's program is killed while it holds text: one new window with the same text and working buttons."""
    desk.host()
    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    old = desk.pids(UI)
    require(len(old) == 1, f"{len(old)} Buffer programs")
    os.kill(old[0], signal.SIGKILL)
    desk.word("shijie")
    desk.wait(lambda: len(desk.pids(UI)) == 1 and desk.pids(UI) != old, "no new Buffer program")
    desk.shows(UI, "世界")
    require("你好" in desk.texts(UI) and desk.text() == "", "the text did not come back")
    require(len(desk.windows(WINDOW)) == 1 and len(desk.pids(UI)) == 1, "more than one Buffer window")
    desk.click(UI, SEND)
    desk.holds("你好")
    desk.click(UI, SEND)
    desk.holds("你好世界")
    desk.gone()


def auto_send(desk, _service):
    """Auto-send types by itself, but not into a locked session, a password field or a host that is gone."""
    desk.host("host", "fields")
    desk.open()
    settings = desk.user / "configuration/preferences.json"
    settings.chmod(0o644)  # as after a careless copy: XSIME does not write to it
    desk.click(UI, "自动上屏：关闭")
    desk.shows(UI, "自动发送设置未保存，请重新加载设置后重试")
    settings.chmod(0o600)
    for title in ("自动上屏：关闭", "自动上屏：1 秒", "自动上屏：2 秒"):
        desk.click(UI, title)
    desk.widget(UI, "自动上屏：3 秒")
    desk.word()
    desk.holds("你好")
    desk.gone()

    desk.open()
    desk.word("shijie")
    desk.shows(UI, "世界")
    desk.saver.lock(True)
    desk.wait(lambda: "世界" not in desk.texts(UI), "the text shows in a locked session")
    desk.never(lambda: desk.text() != "你好", 4, "sent while the session is locked")
    desk.saver.lock(False)
    desk.shows(UI, "世界")
    desk.key("alt+shift+b")
    desk.holds("你好世界")
    desk.gone()

    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    desk.click(HOST, "password", None)
    desk.never(lambda: desk.text() != "你好世界" or desk.field("password"), 4, "sent while a password field has the focus")
    desk.type("abc")
    desk.wait(lambda: desk.field("password") == "abc", "the password field does not get the keys")
    require("你好" not in desk.texts(UI), "the text shows beside a password field")
    desk.stop("host", signal.SIGKILL)
    desk.host("later")
    desk.never(lambda: desk.text(), 1, "sent to a host nobody chose")
    desk.key("alt+shift+b")
    desk.holds("你好")
    desk.gone()
    desk.change(autoSend=False)


def stream(desk, service):
    """意识流输入: type, choose a reading, send piece by piece, go on typing, leave."""
    desk.plugin(STREAM)
    desk.configure(service, plugins={STREAM: {"connector": "openai-compatible", "candidateCount": 5, "latency": "fast"}})
    service.route = "stream"

    def raw(question):
        return json.loads(question[question.rindex("{"):])["rawInput"]

    answers = {"nihaoshijie": ["你好世界。我来了。", "拟好时节。"], "mima": ["密码"]}
    service.readings = lambda question: answers.get(raw(question), [f"[{raw(question)}]"])
    desk.host("host", "fields")
    desk.open()
    desk.word()
    desk.shows(UI, "你好")
    desk.choose("意识流输入")
    desk.resume()
    require("你好" not in desk.texts(UI), "the person's own text is in the line")
    desk.type("nihaoshijie")
    desk.key("Return")
    desk.shows(UI, "1/2")
    desk.named()
    desk.click(UI, "下一个结果")
    desk.shows(UI, "拟好时节。")
    desk.click(UI, COPY)
    desk.wait(lambda: desk.clipboard() == "拟好时节。", "the chosen reading was not copied")
    desk.click(UI, "上一个结果")
    desk.shows(UI, "你好世界。")
    desk.click(UI, SEND)
    desk.holds("你好世界。")
    desk.shows(UI, "我来了。")
    desk.type("zaijian")
    desk.key("Return")
    desk.shows(UI, "[zaijian]")
    require("你好世界。" not in desk.texts(UI) and desk.text() == "你好世界。", "the piece that was sent came back")
    desk.click(UI, SEND)
    desk.holds("你好世界。[zaijian]")

    service.answer_now.clear()
    if not desk.windows(WINDOW):
        desk.open()
    service.questions.clear()
    desk.type("mima")
    desk.key("Return")
    desk.wait(lambda: service.questions, "the service was not asked")
    desk.click(HOST, "second", None)
    desk.wait(lambda: service.closed, "the question goes on after the focus went")
    service.answer_now.set()
    desk.never(lambda: "密码" in desk.texts(UI), 1, "a late answer came back")
    desk.type("ni")
    desk.key("space")
    desk.wait(lambda: desk.field("second") == "你", "the other field does not get ordinary typing")
    desk.click(HOST, "first", None)
    desk.open()
    desk.choose("Default")
    desk.shows(UI, "你好")
    desk.word("shijie")
    desk.shows(UI, "世界")
    desk.click(UI, SEND)
    desk.click(UI, SEND)
    desk.holds("你好世界。[zaijian]你好世界")
    desk.gone()


def switching(desk, service):
    """Another input method ends the capture and takes back the question that runs."""
    desk.plugin(AI)
    desk.configure(service)
    service.route = "slow"
    service.answer_now.clear()
    desk.host()
    desk.open()
    desk.word()
    desk.choose("AI API")
    desk.resume()
    desk.click(UI, GENERATE)
    desk.wait(lambda: service.questions, "the service was not asked")
    desk.run("fcitx5-remote", "-s", "keyboard-us")
    desk.gone()
    desk.wait(lambda: service.closed, "the question goes on")
    service.answer_now.set()
    desk.type("abc")
    desk.holds("abc")
    desk.run("fcitx5-remote", "-s", "rimes")
    desk.open()
    desk.shows(UI, "你好")
    require("回答" not in desk.texts(UI), "a late answer came back")
    desk.choose("Default")
    desk.resume()
    desk.click(UI, SEND)
    desk.holds("abc你好")


def shortcut(desk, _service):
    """The global shortcut from another input method; the start menu entries open or raise their window."""
    desk.host()
    desk.run("fcitx5-remote", "-s", "keyboard-us")
    desk.type("abc")
    desk.holds("abc")
    desk.open()
    desk.wait(lambda: desk.run("fcitx5-remote", "-n") == "rimes", "XSIME was not selected")
    desk.word()
    desk.shows(UI, "你好")
    desk.click(UI, SEND)
    desk.holds("abc你好")
    desk.gone()
    for identity in ("builtin.capsule.notes", "builtin.mailbox.inbox", "builtin.music"):
        desk.plugin(identity)
    for action, title in (("capsule", "^XSIME 胶囊$"), ("mailbox", "^信箱$"), ("settings", "^XSIME 设置$"), ("music", "电音演奏")):
        desk.wait(lambda: json.loads(desk.run("rimes-launch", action))["ok"], f"{action} was refused")
        window = desk.window(title)
        if action == "capsule":
            continue  # like the Buffer it is shown and hidden, and never takes the focus
        desk.wait(lambda: desk.focus()[1] == window, f"{title} is not in front")
        desk.activate(desk.host_window)
        desk.run("rimes-launch", action)
        desk.wait(lambda: desk.focus()[1] == window, f"{title} was not raised")
        require(desk.windows(title) == [window], f"{title} opened twice")
        desk.activate(desk.host_window)


def places(desk, _service):
    """From the menu of the Buffer to 信箱, and by the names at the top of each window on to the next one."""
    for identity in ("builtin.capsule.notes", "builtin.mailbox.inbox"):
        desk.plugin(identity)
    desk.host()
    desk.open()
    desk.click(UI, "缓冲区功能")
    desk.picture("places-buffer")
    desk.click(UI, "信箱", "menu item")
    mailbox = desk.window("^信箱$")
    desk.wait(lambda: desk.focus()[1] == mailbox, "信箱 is not in front")
    desk.picture("places-mailbox")
    desk.click("rimes-mailbox", "打开设置", "push button")
    settings = desk.window("^XSIME 设置$")
    desk.wait(lambda: desk.focus()[1] == settings, "设置 is not in front")
    desk.picture("places-settings")
    desk.click("rimes-settings", "打开信箱", "push button")
    desk.wait(lambda: desk.focus()[1] == mailbox, "信箱 was not raised")
    require(desk.windows("^信箱$") == [mailbox], "信箱 opened twice")
    desk.activate(settings)
    # Like its hotkey, 胶囊 is shown by one press and hidden by the next; an earlier part may have left it open.
    capsule = lambda: bool(desk.windows("^XSIME 胶囊$"))
    for _ in range(2):
        before = capsule()
        desk.click("rimes-settings", "打开胶囊", "push button")
        desk.wait(lambda: capsule() != before, "胶囊 did not follow the press")
        if capsule():
            desk.picture("places-capsule")
    # Two fast presses on a name in the title bar of 设置 leave the mouse and the keys free.
    x, y, width, height = next(iter(desk.look("rimes-settings", "打开信箱", "push button"))).box
    desk.point(x + width + 16, y + height // 2)
    desk.run("xdotool", "click", "--repeat", "2", "--delay", "80", "1")
    desk.wait(lambda: desk.focus()[1] == settings, "设置 is not in front")
    # Leave as the other parts do: the host has the keys again and the Buffer is closed.
    desk.activate(desk.host_window)
    desk.wait(lambda: desk.focus()[1] == desk.host_window, "the host did not get the keys back")
    if desk.windows(WINDOW):
        desk.key("alt+shift+b")
        desk.wait(lambda: not desk.windows(WINDOW) or "已暂停" not in desk.texts(UI), "the Buffer stays paused")
    if desk.windows(WINDOW):
        desk.key("Escape")
    desk.gone()


def position(desk, service):
    """A Buffer window that was moved opens there again after a restart."""
    desk.host()
    desk.open()
    desk.settled()
    x, y, width, _height = desk.frame(desk.window(WINDOW))
    desk.point(x + width // 2, y + 16, "mousedown", 1)
    for step in range(1, 7):
        desk.point(x + width // 2 + 15 * step, y + 16 + 40 * step)
    desk.point(x + width // 2 + 90, y + 256, "mouseup", 1)
    desk.wait(lambda: (desk.user / "windows/buffer.json").exists(), "the position was not saved")
    moved = desk.frame(desk.window(WINDOW))
    require(moved[:2] == (x + 90, y + 240), f"moved to {moved}, from {x}, {y}")
    desk.key("Escape")
    desk.stop("host")
    desk.stop("fcitx5")
    desk.wait(lambda: not desk.pids(UI), "the Buffer program outlives Fcitx5")
    (desk.root / "fcitx5.log").unlink()
    desk.fcitx(desk.shared)
    desk.run("rimes-launch", "buffer")
    window = desk.window(WINDOW)
    desk.wait(lambda: desk.frame(window) == moved, lambda: f"opened at {desk.frame(window)}, not {moved}")


PARTS = {part.__name__: part for part in (typing, generation, errors, killed, auto_send, stream, switching, shortcut, places, position)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=Path)
    parser.add_argument("shared", type=Path)
    parser.add_argument("parts", nargs="*")
    parser.add_argument("--pictures", type=Path, help="a picture of the screen for every part that fails")
    parser.add_argument("--keep-going", action="store_true")
    arguments = parser.parse_intermixed_args()
    failed = 0
    with tempfile.TemporaryDirectory(prefix="xsime-buffer-windows-") as directory:
        desk, service = Session(arguments.build, directory, arguments.pictures), Service()
        try:
            desk.window_manager()
            desk.saver, desk.shared = ScreenSaver(os.environ["DBUS_SESSION_BUS_ADDRESS"]), arguments.shared.resolve()
            desk.fcitx(desk.shared)
            for name in arguments.parts or PARTS:
                started = time.monotonic()
                service.reset()
                try:
                    PARTS[name](desk, service)
                    require(not service.failures, f"the service refused a request: {service.failures}")
                    print(f"ok: {name} ({time.monotonic() - started:.1f} s): {PARTS[name].__doc__}", flush=True)
                except (Failure, GLib.Error, subprocess.SubprocessError, OSError) as error:
                    failed += 1
                    desk.picture(name)
                    print(f"FAIL: {name}: {error}", flush=True)
                    traceback.print_exc()
                    print(*[line for line in desk.log("fcitx5").splitlines() if "buffer" in line][-25:], sep="\n", file=sys.stderr)
                    if not arguments.keep_going:
                        break
        finally:
            desk.close()
            service.end()
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
