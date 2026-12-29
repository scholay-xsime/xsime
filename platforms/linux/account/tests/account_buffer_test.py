#!/usr/bin/env python3
"""犀术AI in the Buffer as a person uses it: real settings window, Buffer, Fcitx5, Rime, keyring and host.

    dbus-run-session --config-file=../../ime/tests/portal_fixture_bus.conf -- xvfb-run -a -s "-screen 0 1280x900x24" python3 account_buffer_test.py BUILD RIME_DATA [PICTURES]

The service is the stand-in of the other tests. Ordinary typing goes on in every state of the account.
"""
import os
from pathlib import Path
import signal
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / "ime/tests/e2e")]
from account_window_test import APP, Account, require  # noqa: E402
from buffer_windows import AI, EDIT, GENERATE, PASTE, SEND, STOP, UI, Session  # noqa: E402
from real_desktop import ScreenSaver  # noqa: E402
from stand_in_site import END, delta, sse  # noqa: E402

LABEL = "内容由 AI 生成"


def says(*pieces):
    """One answer of the model, piece by piece; a number is a pause."""
    return 200, [piece if isinstance(piece, (int, float)) else sse(delta(piece)) for piece in pieces] + [sse(*END)]


def typed(desk):
    """A word reaches the host as fast as ever."""
    before, started = desk.text(), time.monotonic()
    desk.word()
    desk.wait(lambda: desk.text() == before + "你好", "ordinary typing does not arrive", 2)
    return time.monotonic() - started


def signed_out(desk, account):
    """Neither account nor keyring: typing works, and no process for the account is started."""
    typed(desk)
    require(not desk.pids("rimes-account"), "typing started the account")


def signing_in(desk, account):
    """The account is made in the settings window; the Buffer needs nothing else."""
    account.keyring()
    account.show()
    page = account.begin()
    account.come_back(account.site.agree(page))
    desk.shows(APP, "去安装…")
    desk.stop("settings")
    desk.activate(desk.host_window)
    typed(desk)


def a_plugin(desk, account):
    """A plug-in that is installed now asks 犀术AI without any further setting."""
    desk.plugin("builtin.polisher")
    account.site.answers.append((200, [sse(delta('{"blocks":[{"text":"润色好的话"}]}'), *END)]))
    desk.open()
    desk.clipboard("要润色的话")
    desk.click(UI, PASTE)
    desk.choose("Polisher")
    desk.resume()
    desk.picture("buffer-new-computer")
    desk.click(UI, GENERATE)
    desk.shows(UI, "润色好的话")
    require(LABEL in desk.texts(UI), "the label for AI text is missing")
    desk.picture("buffer-polisher")
    desk.choose("Default")
    desk.key("Escape")
    desk.gone()
    desk.plugin(AI)


def as_it_is_typed(desk, account):
    """意识流输入 is not connected with 犀术AI: it says at once that it has no AI, and sends nothing."""
    asked = len(account.site.asked)
    desk.open()
    desk.choose("意识流输入")
    desk.resume()
    desk.word()
    desk.wait(lambda: any("请先在设置中配置 AI API" in text for text in desk.texts(UI)), lambda: f"nothing is said: {desk.texts(UI)}")
    desk.picture("buffer-stream-input")
    desk.never(lambda: len(account.site.asked) > asked, 2, "what is typed was sent")
    desk.choose("Default")
    desk.key("Escape")
    desk.gone()


def generation(desk, account):
    """The answer grows in the window, wears its label and is sent by hand."""
    account.site.answers.append(says("第一段。", 1.5, "第二段。"))
    before, focus = desk.text(), desk.focus()
    desk.open()
    desk.clipboard("请润色这句话")
    desk.click(UI, PASTE)
    desk.shows(UI, "请润色这句话")
    desk.choose("AI API")
    desk.resume()
    desk.click(UI, GENERATE)
    desk.wait(lambda: any("第一段。" in text for text in desk.texts(UI)), "nothing is shown before the end", 1.4)
    desk.shows(UI, "第二段。")
    require(LABEL in desk.texts(UI), "the label for AI text is missing")
    desk.picture("buffer-answer")
    desk.click(UI, SEND)
    desk.wait(lambda: desk.text() == before + "第一段。", "the first block was not sent")
    desk.click(UI, SEND)
    desk.wait(lambda: desk.text() == before + "第一段。第二段。", "the second block was not sent")
    require("请润色这句话" in str(account.site.asked[-1]["messages"]), "the service got another text")
    desk.gone()
    desk.unmoved(focus)


def refusals(desk, account):
    """What the service refuses is said in the window, the text stays, and typing goes on."""
    def refused(code, status):
        return status, {"error": {"code": code, "message": "x"}}

    desk.open()
    desk.clipboard("留下的原文")
    desk.click(UI, PASTE)
    for answer, words, name in ((refused("ai_content_refused", 400), "这段内容没有通过审核，请换个说法再试。", "buffer-refused"),
                                (refused("ai_daily_limit", 429), "次数已用完", "buffer-used-up")):
        account.site.answers.append(answer)
        asked = len(account.site.asked)
        desk.click(UI, GENERATE)
        desk.wait(lambda: any(words in text for text in desk.texts(UI)), lambda: f"{words} is not said: {desk.texts(UI)}")
        require("留下的原文" in desk.texts(UI) and LABEL not in desk.texts(UI), "the text was lost or is called AI text")
        require(len(account.site.asked) == asked + 1, "one press asked more than once")
        desk.picture(name)
    account.site.answers.append(says(4, "太晚了。"))
    lost = account.site.lost
    desk.click(UI, GENERATE)
    desk.widget(UI, STOP)
    desk.word()
    desk.shows(UI, "你好", 2)
    desk.never(lambda: "太晚了。" in desk.texts(UI), 4.5, "an answer for the older text came")
    require(account.site.lost > lost, "the question went on")


def helper_gone(desk, account):
    """The process that holds the account is killed: the next question starts it again."""
    pids = desk.pids("rimes-account")
    require(len(pids) == 1, f"{len(pids)} processes hold the account")
    os.kill(pids[0], signal.SIGKILL)
    account.site.answers.append(says("又回来了。"))
    desk.click(UI, GENERATE)
    desk.shows(UI, "又回来了。")
    desk.click(UI, EDIT)


def offline(desk, account):
    """The service cannot be reached: said in words; typing does not wait for it."""
    account.site.close()
    desk.click(UI, GENERATE)
    desk.wait(lambda: any("网络" in text or "连接" in text for text in desk.texts(UI)), lambda: f"nothing is said: {desk.texts(UI)}", 30)
    desk.picture("buffer-offline")
    desk.key("Escape")
    desk.gone()
    typed(desk)
    account.site.open()


def ended(desk, account):
    """The sign-in was ended at the service: said once, and the person's text is still there."""
    account.site.end_sign_ins()
    desk.open()
    desk.click(UI, GENERATE)
    desk.wait(lambda: any("登录" in text for text in desk.texts(UI)), lambda: f"nothing is said: {desk.texts(UI)}")
    require("留下的原文" in desk.texts(UI), "the text was lost")
    desk.picture("buffer-ended")
    desk.key("Escape")
    desk.gone()
    typed(desk)


def main():
    with tempfile.TemporaryDirectory(prefix="xsime-account-buffer-") as directory:
        desk = Session(sys.argv[1], directory, sys.argv[3] if len(sys.argv) > 3 else None)
        try:
            desk.window_manager()
            desk.saver = ScreenSaver(os.environ["DBUS_SESSION_BUS_ADDRESS"])
            account = Account(desk)
            desk.fcitx(Path(sys.argv[2]).resolve())
            desk.host()
            for part in (signed_out, signing_in, a_plugin, as_it_is_typed, generation, refusals, helper_gone, offline, ended):
                started = time.monotonic()
                try:
                    part(desk, account)
                except Exception:
                    desk.picture(f"failed-{part.__name__}")
                    print(*[line for line in desk.log("fcitx5").splitlines() if "buffer" in line][-25:], sep="\n", file=sys.stderr)
                    raise
                print(f"ok: {part.__name__} ({time.monotonic() - started:.1f} s): {part.__doc__}", flush=True)
        finally:
            desk.close()


if __name__ == "__main__":
    main()
