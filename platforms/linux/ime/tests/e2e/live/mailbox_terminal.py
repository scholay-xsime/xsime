"""新建会话 starts the person's own shell, and Codex and Claude Code from ~/.local/bin or PATH; a missing one is said."""
from live_desktop import main, wait


def scenario(desktop):
    work = desktop.home / "公开项目"
    work.mkdir()
    started = desktop.root / "started"

    def program(path):
        """Notes how it was started and then waits for keys, as a real one."""
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(f'#!/bin/sh\necho "$0 $* in $PWD" >> {started}\nread line\necho "typed $line" >> {started}\nread line\n')
        path.chmod(0o755)
        return path

    def notes():
        return started.read_text().splitlines() if started.exists() else []

    shell = program(desktop.root / "bin/public-shell")
    env = dict(desktop.env, SHELL=str(shell), PATH=f"{desktop.root}/bin:{desktop.env['PATH']}")
    desktop.start("mailbox", desktop.build / "rimes-mailbox", "--module", "terminal", env=env, cwd=work)
    window = desktop.program("rimes-mailbox")

    def new(kind):
        window.click(name="terminal-kind")
        window.click(type="GtkMenuItem", label=kind)
        window.gone(type="GtkMenuItem")
        window.click(name="terminal-new")
        window.click(text="公开项目", inside="选择此终端会话的工作目录")
        window.click(type="GtkButton", label="启动会话")
        window.gone(type="GtkButton", label="启动会话")

    window.click(name="terminal-kind")
    choices = [window.one(type="GtkMenuItem", label=kind) for kind in ("Codex", "Claude Code", "Shell")]
    x, y = choices[2]["box"][:2]
    assert not desktop.shows_color({"at": [x + 5, y + 5]}, "#ffffff"), "white words on a white list"
    desktop.key("Escape")
    window.gone(type="GtkMenuItem")

    new("Shell")
    wait(lambda: notes() == [f"{shell} -l in {work}"], lambda: f"started: {notes()}")
    window.one(text="Shell · 运行中")
    window.click(name="terminal-host")
    desktop.type("public")
    desktop.key("Return")
    wait(lambda: notes()[1:] == ["typed public"], lambda: f"the keys do not arrive: {notes()}")

    new("Codex")
    window.one(contains="未找到 Codex，请先安装相应 CLI。")
    assert len(notes()) == 2, notes()

    # Installed for this person only, and somewhere in PATH.
    codex = program(desktop.home / ".local/bin/codex")
    claude = program(desktop.root / "bin/claude")
    for kind, path in (("Codex", codex), ("Claude Code", claude)):
        new(kind)
        wait(lambda: notes()[-1] == f"{path}  in {work}", lambda: f"started: {notes()}")
        window.one(text=kind + " · 运行中")
    assert not window.nameless(), window.nameless()


main(scenario)
