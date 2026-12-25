"""The Mailbox window on an old library: badge, filters, a long message, rename, archive, find, theme and size."""
import fcntl
import json
import os
import uuid

from live_desktop import main, wait

LONG = "".join(f"第{line:04}行公开正文。" for line in range(1200))  # 12,000 characters


def thread(title, body, unread=True, chat=False, **more):
    """As an early version wrote it: only what is needed, and one field nobody knows here."""
    return {"id": str(uuid.uuid4()).upper(), "title": title, "unread": unread, "createdAt": 721692800,
            "updatedAt": 721692800, "sequence": 1, "x_public": {"keep": title},
            "source": {"displayName": "公开来源", "identifier": "public", "kind": "openAICompatible" if chat else "http",
                       "replyCapability": "aiContinuation" if chat else "localNotesOnly", "x_public": 1},
            "messages": [{"id": str(uuid.uuid4()).upper(), "role": "inbound", "author": "公开来源", "body": body,
                          "createdAt": 721692800, "x_public": True}], **more}


def scenario(desktop):
    store = desktop.user / "mailbox/mailbox.json"

    def save(threads):
        store.parent.mkdir(mode=0o700, exist_ok=True)
        for number, item in enumerate(threads, 1):
            item["sequence"] = number
        fresh, lock = store.with_name(".live.json"), store.with_name(".lock")
        fresh.touch(mode=0o600)
        fresh.write_text(json.dumps({"schemaVersion": 1, "nextSequence": len(threads) + 1, "threads": threads,
                                     "x_public": ["keep"]}, ensure_ascii=False))
        lock.touch(mode=0o600)
        with lock.open("r+") as held:  # as every writer: the window marks messages as read meanwhile
            fcntl.flock(held, fcntl.LOCK_EX)
            os.replace(fresh, store)

    def saved(title):
        return next(item for item in json.loads(store.read_text())["threads"] if item["title"] == title)

    desktop.start("mailbox", desktop.build / "rimes-mailbox", "--module", "inbox")
    window = desktop.program("rimes-mailbox")

    def badge(expected):
        wait(lambda: [row["text"] for row in window.find(cls="mailbox-badge") if row["text"]] == expected,
             lambda: f"badge {[row['text'] for row in window.find(cls='mailbox-badge')]} instead of {expected}")

    def titles():
        return [row["text"] for row in window.find(cls="mailbox-list-name")]

    def lists(*expected):
        wait(lambda: sorted(titles()) == sorted(expected), lambda: f"the list shows {titles()} instead of {expected}")

    # Nothing there yet.
    window.one(contains="等待下一份收件")
    window.one(contains="会汇集在这里")
    badge([])
    assert not window.nameless(), window.nameless()

    # Many unread, then one, then none.
    long = thread("公开长文", LONG)
    others = [thread(f"公开收件{number}", "公开正文") for number in range(10)]
    save([long, *others])
    badge(["9+"])
    waiting = thread("待审收件", "请确认")
    waiting["review"] = {"messageID": waiting["messages"][0]["id"], "state": "pending"}
    archived = thread("旧的收件", "公开正文", unread=False, archivedAt=721692800)
    chat = thread("公开对话", "一个回答", unread=False, chat=True)
    save([long, waiting, archived, chat, thread("读过的收件", "公开正文", unread=False)])
    badge(["2"])
    lists("公开长文", "待审收件", "读过的收件")
    for name, expected in (("unread", ["公开长文", "待审收件"]), ("attention", ["待审收件"]), ("archived", ["旧的收件"]),
                           ("all", ["公开长文", "待审收件", "读过的收件"])):
        window.click(name="mailbox-filter-" + name)
        lists(*expected)

    # The long message opens at its start and can be read to its end.
    window.click(cls="mailbox-list-row", label="公开长文")
    wait(lambda: any(LONG in row["text"] for row in window.find(inside="mailbox-transcript", shown=False)), "long message")
    end = {"type": "GtkButton", "label": "加入 Buffer"}
    wait(lambda: not window.find(**end), "the end of the message is already in view")
    badge(["1"])
    window.reveal("mailbox-transcript", notches=5, **end)
    x, y = window.one(**end)["at"]
    assert not desktop.empty(x, y - 120, 200, 90), "the message ends in an empty page"
    window.click(cls="mailbox-list-row", label="待审收件")
    badge([])
    assert not window.nameless(), window.nameless()

    # Rename, archive and find a conversation.
    window.click(name="mailbox-nav-chat")
    window.click(cls="mailbox-list-row", label="公开对话")
    window.click(label="重命名")
    window.fill("改名的对话", type="GtkEntry", inside="重命名")
    window.click(type="GtkButton", label="保存")
    lists("改名的对话")
    window.fill("没有这样的", name="mailbox-search")
    window.one(contains="没有找到匹配的内容")
    window.fill("改名", name="mailbox-search")
    lists("改名的对话")
    window.click(label="归档", cls="mailbox-tool")
    lists()
    window.click(name="mailbox-filter-archived")
    lists("改名的对话")
    window.click(label="移回收件")
    lists()
    window.click(name="mailbox-filter-all")
    lists("改名的对话")

    # What this version does not know came through all these changes.
    changed = saved("改名的对话")
    assert changed["x_public"] == {"keep": "公开对话"} and changed["source"]["x_public"] == 1, changed
    assert changed["messages"][0]["x_public"] is True and "archivedAt" not in changed, changed
    assert json.loads(store.read_text())["x_public"] == ["keep"] and saved("公开长文")["messages"][0]["body"] == LONG

    # A new theme reaches the open window, and the window keeps its smallest size.
    page = window.one(name="mailbox-transcript")
    assert desktop.shows_color(page, "#1e1e1e")
    desktop.configure(theme="day")
    wait(lambda: desktop.shows_color(window.one(name="mailbox-transcript"), "#ffffff"), "the open window keeps the old theme")
    desktop.run("xdotool", "windowsize", desktop.window("^Mailbox$"), 200, 150)
    wait(lambda: window.find(title="Mailbox")[0]["box"][2:] != [1000, 700], "no new size")
    wait(lambda: window.find(title="Mailbox")[0]["box"][2:] == [680, 500], lambda: str(window.find(title="Mailbox")[0]["box"]))


main(scenario)
