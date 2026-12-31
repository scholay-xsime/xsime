#!/usr/bin/env python3
"""The settings window by mouse: names, a plug-in's own settings, the switch, a damaged file.

    dbus-run-session -- xvfb-run -a python3 settings_window_test.py BUILD
"""
from pathlib import Path
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests/helpers"))
from real_desktop import BUTTONS, Desktop, Failure  # noqa: E402

APP, WINDOW = "rimes-settings", "^XSIME 设置$"
PAGES = ("输入法", "外观", "缓冲区", "信箱", "胶囊", "连接器", "插件", "维护", "并击", "统计", "打字测速", "词库学习", "账号", "XSIME")
PLUGIN = "builtin.stream-input"


def require(value, message):
    if not value:
        raise Failure(message)


def start(desk):
    process = desk.start("settings", APP)
    desk.activate(desk.window(WINDOW))
    return process


def page(desk, title):
    """A page of the left column. One past the edge of the window is turned into sight with the wheel first, as a person does."""
    def in_sight():
        column = [node for node in desk.widgets(APP, hidden=True) if node.role == "push button" and node.name in PAGES]
        shown = [node.showing for node in column]
        at = next((index for index, node in enumerate(column) if node.name == title), None)
        top = desk.widget(APP, "设置", "push button").box
        low = max(node.box[1] + node.box[3] for node in desk.look(APP, role="frame"))
        high = top[1] + top[3] + 9
        if at is None:
            return False
        box = column[at].box
        if shown[at] and high <= box[1] and box[1] + box[3] <= low:
            return True
        # What is past the upper edge has pages in sight after it.
        up = any(shown[at + 1:]) if not shown[at] else box[1] < high
        desk.point(top[0], (high + low) // 2, "click", 4 if up else 5)
        return False
    desk.wait(in_sight, f"{title} cannot be turned into sight")
    desk.click(APP, title, "push button")


def readable(desk, name, role):
    """The words stand out from what is behind them."""
    dark, light = desk.shades(desk.widget(APP, name, role).box)
    require(light - dark > 90, f"{name} cannot be read: shades {dark} to {light}")


def place(desk):
    """The page and its sub-page, as the head of the window says at the right."""
    head = desk.widget(APP, "关闭设置").box
    labels = [node for node in desk.widgets(APP) if node.role == "label" and 0 < node.box[1] - head[1] < 60]
    return max(labels, key=lambda node: node.box[0] + node.box[2]).name if labels else ""


def names(desk):
    """Every button of every page has a name for a screen reader."""
    nameless = {}
    for title in PAGES:
        page(desk, title)
        desk.wait(lambda: place(desk).split(" · ")[0] == title, f"{title} was not opened")
        parts = place(desk).split(" · ")
        require(len(parts) == len(set(parts)), f"a name is there twice: {parts}")
        buttons = [node for node in desk.widgets(APP, hidden=True) if node.role in BUTTONS]
        require(len(buttons) > len(PAGES), f"{title} shows no buttons")
        silent = [(node.role, node.box) for node in buttons if not node.name.strip()]
        if silent:
            nameless[title] = silent
    require(not nameless, f"buttons without a name: {nameless}")


def plugin(desk):
    """A plug-in's own settings are saved and are there after a restart; its switch works."""
    def dialog():
        page(desk, "插件")
        desk.click(APP, "缓冲区插件", "push button")
        desk.click(APP, "配置意识流输入")
        return desk.widget(APP, "候选数量", "spin button")

    count = dialog()
    require(count.value == 5, f"the count starts at {count.value}")
    readable(desk, "候选数量", "label")
    require(not desk.unnamed(APP), f"buttons without a name: {desk.unnamed(APP)}")
    desk.click(APP, "候选数量", "spin button")
    desk.key("ctrl+a", "3", "Tab")
    desk.click(APP, "响应节奏", "combo box")
    desk.click(APP, "灵敏", "menu item")
    desk.click(APP, "保存")
    desk.shows(APP, "已保存")
    saved = desk.preferences()["plugins"][PLUGIN]
    require((saved["candidateCount"], saved["latency"]) == (3, "fast"), f"saved {saved}")
    desk.stop("settings")
    start(desk)
    count = dialog()
    require(count.value == 3, f"the count is {count.value} after a restart")
    desk.click(APP, "取消")

    for word, enabled in (("已停用", False), ("已启用", True)):
        desk.click(APP, "启用意识流输入")
        desk.wait(lambda: desk.installed(PLUGIN)["enabled"] == enabled, f"the switch did not make it {word}")
    desk.stop("settings")


def damaged(desk):
    """A damaged settings file is named in a window and stays as it is."""
    target = desk.user / "configuration/preferences.json"
    whole = target.read_bytes()
    broken = whole[:-20]
    target.write_bytes(broken)
    process = desk.start("settings", APP)
    desk.shows(APP, "无法打开设置")
    require(any("已原样保留" in text and str(target.parent) in text for text in desk.texts(APP)), "the message does not name the folder")
    readable(desk, "无法打开设置", "label")
    desk.click(APP, "关闭")
    desk.wait(lambda: process.poll() is not None, "the message does not close")
    require(target.read_bytes() == broken, "the damaged file was changed")
    target.write_bytes(whole)
    start(desk)
    page(desk, "插件")


def main():
    with tempfile.TemporaryDirectory(prefix="xsime-settings-window-") as directory:
        desk = Desktop(sys.argv[1], directory, sys.argv[2] if len(sys.argv) > 2 else None)
        try:
            desk.window_manager()
            start(desk)
            for part in (names, plugin, damaged):
                started = time.monotonic()
                try:
                    part(desk)
                except Exception:
                    desk.picture(f"settings-{part.__name__}")
                    raise
                print(f"ok: {part.__name__} ({time.monotonic() - started:.1f} s): {part.__doc__}", flush=True)
        finally:
            desk.close()


if __name__ == "__main__":
    main()
