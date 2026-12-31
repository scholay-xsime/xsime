"""What other programs copy arrives in 临时 with its kind and the name of the program; nothing is read while the session is locked."""
import sqlite3
import sys

from live_desktop import HERE, main, wait


def scenario(desktop):
    picture, paper = desktop.root / "公开图片.png", desktop.root / "公开文件.pdf"
    desktop.run("convert", "-size", "64x64", "xc:#ff00ff", picture)
    paper.write_text("%PDF-1.4 invented")
    desktop.configure(plugins={"builtin.capsule.temporary": {"captureEnabled": True}})
    desktop.fcitx(without=("clipboard",))  # it reads the clipboard for itself
    host = desktop.host()

    def history():
        with sqlite3.connect(f"file:{desktop.user}/capsule/clipboard/history-v1.sqlite3?mode=ro", uri=True) as store:
            return store.execute("select kind, title, application from history order by captured").fetchall()

    def arrives(*expected):
        wait(lambda: history()[-1:] == [expected], lambda: f"history: {history()} without {expected}")

    desktop.open("alt+shift+c")
    rail = desktop.program("rimes-capsule")
    rail.click(cls="rimes-tab", label="剪贴板")
    rail.one(name="rimes-chrome")

    def counted(name):
        """A program that owns the clipboard and counts who asks."""
        desktop.start(name, sys.executable, HERE / "clipboard_counter.py")
        wait(lambda: "ready" in desktop.log(name), name)
        return lambda: desktop.log(name).count("request")

    # The owner that counts works: an open session does ask it.
    wait(counted("open-owner"), "request in an open session")
    desktop.copy("public-notes", "text", "公开文字")
    arrives("text", "公开文字", "public-notes")
    desktop.copy("public-painter", "image", picture)
    arrives("image", "图像", "public-painter")
    desktop.copy("public-files", "file", paper)
    arrives("files", "公开文件.pdf", "public-files")
    for name in ("public-notes", "public-painter", "public-files"):
        rail.one(contains=name)
    assert not rail.nameless(), rail.nameless()

    # The same from a Qt program, copied there by the keys.
    desktop.start("qt", desktop.build / "rimes-qt-host", desktop.root / "qt.txt", 240000)
    desktop.activate("^RIMES Qt host$")
    desktop.type("invented")
    wait(lambda: "invented" in (desktop.root / "qt.txt").read_text(), "text in the Qt host")
    desktop.key("ctrl+a", "ctrl+c")
    arrives("text", "invented", "rimes-qt-host")

    # Locked: not one request, and nothing is made up for afterwards.
    desktop.activate("^RIMES GTK host$")
    if not rail.find(name="rimes-chrome"):
        desktop.open("alt+shift+c")
    rail.one(name="rimes-chrome")
    before = history()
    desktop.lock()
    rail.gone(name="rimes-chrome")
    asked = counted("locked-owner")
    desktop.lock(False)
    desktop.open("alt+shift+c")
    rail.one(name="rimes-chrome")
    assert asked() == 0, desktop.log("locked-owner")
    desktop.copy("public-notes", "text", "解锁以后")
    arrives("text", "解锁以后", "public-notes")
    assert asked() == 0 and history()[:-1] == before, history()
    assert host() == ""


main(scenario)
