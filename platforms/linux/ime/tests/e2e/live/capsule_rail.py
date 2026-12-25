"""The Capsule rail with the mouse and the keys, while another program keeps the focus."""
from live_desktop import main, wait

HOST = "RIMES GTK host"


def scenario(desktop):
    desktop.record("note", "公开清单", "- [ ] 第一件事", capsule_note_format="bullet")
    desktop.record("note", "公开笔记甲", "第一行甲\n第二行甲", capsule_note_format="other")
    desktop.record("note", "公开笔记乙", "只有一行乙", capsule_note_format="other")
    paper = desktop.root / "公开说明.txt"
    paper.write_text("公开说明的正文")
    desktop.record("resource", "公开说明", str(paper), capsule_resource_type="document")
    desktop.fcitx()
    host = desktop.host()
    rail = desktop.program("rimes-capsule")

    def titles():
        return [row["text"] for row in rail.find(name="rimes-card-title")]

    def chosen():
        """Title of the chosen card."""
        rows = rail.tree()
        cards = [index for index, row in enumerate(rows) if "rimes-card-selected" in row["classes"]]
        return [row["text"] for row in rows if row["name"] == "rimes-card-title" and rows[row["parent"]]["parent"] in cards]

    def tab():
        return [row["label"] for row in rail.find(cls="rimes-tab-active")]

    def shows(what, expected):
        wait(lambda: what() == expected, lambda: f"{what.__name__}: {what()} instead of {expected}")
        assert desktop.active_title() == HOST, "the rail took the focus"

    # The mouse: modules, filters, a card.
    desktop.open("alt+shift+c")
    shows(titles, ["公开笔记乙", "公开笔记甲", "公开清单"])
    for module in ("临时", "捕获", "密码", "资源"):
        rail.click(cls="rimes-tab", label=module)
        shows(tab, [module])
        assert not rail.nameless(), rail.nameless()
    shows(titles, ["公开说明"])
    rail.click(cls="rimes-tab", label="笔记")
    shows(titles, ["公开笔记乙", "公开笔记甲", "公开清单"])
    rail.click(cls="rimes-filter", label="Bullet")
    shows(titles, ["公开清单"])
    rail.click(cls="rimes-filter", label="其他")
    shows(titles, ["公开笔记乙", "公开笔记甲"])
    rail.click(cls="rimes-filter", label="全部")
    shows(titles, ["公开笔记乙", "公开笔记甲", "公开清单"])
    shows(chosen, ["公开笔记乙"])
    rail.click(name="rimes-card-title", text="公开笔记甲")
    shows(chosen, ["公开笔记甲"])
    assert host() == ""
    rail.click(name="rimes-card-title", text="公开笔记甲", times=2)
    assert not rail.nameless(), rail.nameless()
    rail.click(cls="capsule-detail-value", text="第二行甲", times=2)
    wait(lambda: host() == "第二行甲", lambda: f"the host holds {host()!r}")

    assert desktop.active_title() == HOST, "the rail took the focus"

    # The keys go to the rail and not to the host: back, cards, modules, close.
    desktop.key("Escape")
    shows(titles, ["公开笔记乙", "公开笔记甲", "公开清单"])
    shows(chosen, ["公开笔记甲"])
    desktop.key("Right")
    shows(chosen, ["公开清单"])
    desktop.key("Left", "Left")
    shows(chosen, ["公开笔记乙"])
    desktop.key("Tab")
    shows(tab, ["资源"])
    desktop.key("shift+Tab")
    shows(tab, ["笔记"])
    desktop.key("Return")
    wait(lambda: host() == "第二行甲只有一行乙", lambda: f"the host holds {host()!r}")
    rail.gone(name="rimes-chrome")
    desktop.open("alt+shift+c")
    rail.one(name="rimes-chrome")
    desktop.key("Escape")
    rail.gone(name="rimes-chrome")
    desktop.open("alt+shift+c")
    rail.click(label="关闭 Capsule")
    rail.gone(name="rimes-chrome")
    assert desktop.active_title() == HOST and host() == "第二行甲只有一行乙"

    # 管理 opens the window with the list; Esc there comes back to the rail.
    desktop.open("alt+shift+c")
    rail.click(type="GtkButton", label="管理")
    rail.one(name="capsule-list")
    wait(lambda: desktop.active_title() == "Capsule", "the manager is not in front")
    desktop.key("Escape")
    rail.one(name="rimes-chrome")
    rail.gone(name="capsule-list")


main(scenario)
