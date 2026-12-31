"""A secret note goes into the vault with its button, and what is shown there hides again by itself and at a lock."""
from live_desktop import main, wait

SECRET = "invented-secret-8f3a"


def scenario(desktop):
    note = desktop.record("note", "公开测试账号", f"- 用户名：public-user\n- 密码：{SECRET}", capsule_note_format="other")
    desktop.fcitx()
    desktop.host()
    desktop.open("alt+shift+c")
    window = desktop.program("rimes-capsule")
    window.click(type="GtkButton", label="管理")
    window.click(cls="capsule-entry")
    window.click(label="移入密码库…", type="GtkButton")
    window.click(type="GtkButton", label="确认")

    def unlock():
        """The first code of the vault, four groups of letters pressed together."""
        window.click(name="vault-chord-input")
        for chord in ("rh", "wo", "cvn", "qu"):
            desktop.run("xdotool", *(part for change in ("keydown", "keyup") for letter in chord for part in (change, letter)))

    def shown():
        return SECRET in " ".join(row["text"] + row["label"] for row in window.find(shown=False))

    window.one(contains="输入查看口令，将笔记加密移入密码库")
    unlock()
    wait(lambda: not note.exists(), "the note is still an ordinary file")
    window.one(name="vault-title", text="公开测试账号")
    assert not window.nameless(), window.nameless()

    # Opened: the password stays covered until its eye is pressed, and then for 15 seconds.
    unlock()
    window.one(name="vault-row-1")
    assert not shown() and not window.nameless(), window.nameless()
    window.click(name="vault-reveal-1")
    wait(shown, lambda: f"revealed: {window.words()}")
    desktop.advance(13)
    window.one(name="vault-row-1")
    assert shown(), "hidden too early"
    desktop.advance(2)
    wait(lambda: not shown(), "a revealed field stays after 15 seconds")
    window.one(name="vault-row-1")
    # The whole detail closes 60 seconds after it was opened.
    desktop.advance(35)
    window.one(name="vault-row-1")
    desktop.advance(10)
    window.gone(name="vault-row-1")

    # The same for the editor.
    unlock()
    window.click(name="vault-edit")
    wait(shown, lambda: f"editor: {window.words()}")
    desktop.advance(15)
    wait(lambda: not shown(), "the editor stays after 15 seconds")

    # A lock of the session closes it at once.
    unlock()
    window.click(name="vault-reveal-1")
    wait(shown, "revealed before the lock")
    desktop.lock()
    wait(lambda: not shown() and not window.find(name="vault-row-1"), "the vault stays open in a locked session")
    desktop.lock(False)

    # No log, no Capsule file and nothing else of this home folder holds the secret.
    for path in desktop.root.rglob("*"):
        if path.is_file():
            assert SECRET.encode() not in path.read_bytes(), f"{path} holds the secret"


main(scenario, clock_program="rimes-capsule")
