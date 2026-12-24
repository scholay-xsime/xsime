"""The Capsule window as a person uses it: write, find and delete a note, look through the resources."""
from live_desktop import main, wait

PINK = "#ff00ff"


def one_page_pdf(path):
    """A page that is pink all over."""
    page = b"1 0 1 rg 0 0 200 200 re f"
    objects = [b"<</Type/Catalog/Pages 2 0 R>>", b"<</Type/Pages/Kids[3 0 R]/Count 1>>",
               b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]/Contents 4 0 R>>",
               b"<</Length %d>>stream\n%s\nendstream" % (len(page), page)]
    data, places = b"%PDF-1.4\n", []
    for number, value in enumerate(objects, 1):
        places.append(len(data))
        data += b"%d 0 obj%s endobj\n" % (number, value)
    start = len(data)
    data += b"xref\n0 5\n0000000000 65535 f \n" + b"".join(b"%010d 00000 n \n" % place for place in places)
    path.write_bytes(data + b"trailer<</Size 5/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n" % start)


def scenario(desktop):
    files = desktop.root / "files"
    files.mkdir()
    one_page_pdf(files / "paper.pdf")
    desktop.run("convert", "-size", "64x64", "xc:" + PINK, files / "picture.png")
    (files / "text.md").write_text("公开文档的第一句话")
    (files / "clip.webm").write_bytes(b"\x1a\x45\xdf\xa3 invented")
    desktop.record("note", "公开旧笔记", "旧笔记的正文", capsule_note_format="other")
    damaged = desktop.record("note", "损坏的笔记", "这一份会被截断", capsule_note_format="other")
    damaged.write_text(damaged.read_text().split("\n---")[0])
    video = desktop.record("video", "公开视频", str(files / "clip.webm"), x_public="保留")
    skill = desktop.record("skill", "公开技能", str(files / "text.md"), x_public="保留")
    desktop.record("pdf", "公开文献", str(files / "paper.pdf"))
    desktop.record("resource", "公开文档", str(files / "text.md"), capsule_resource_type="document")
    desktop.record("resource", "公开图片", str(files / "picture.png"), capsule_resource_type="other")
    desktop.fcitx()
    desktop.host()
    desktop.open("alt+shift+c")
    window = desktop.program("rimes-capsule")
    window.click(type="GtkButton", label="管理")

    def titles():
        return [row["text"] for row in window.find(cls="name", inside="capsule-list")]

    def lists(*expected):
        wait(lambda: titles() == list(expected), lambda: f"the list shows {titles()} instead of {expected}")

    def notes():
        return {path.read_text() for path in (desktop.user / "capsule/entries").glob("*.md")}

    # A damaged file does not hide the good ones, and stays as it is.
    before = damaged.read_bytes()
    wait(lambda: "公开旧笔记" in titles(), lambda: f"the list shows {titles()}")

    # Write, change, find and delete a note.
    window.click(name="capsule-new")
    window.fill("新写的笔记", name="capsule-title")
    window.fill("一句摘要", name="capsule-summary")
    window.fill("新笔记的正文", name="capsule-body")
    assert "富文本" in window.choices(name="capsule-format")
    window.click(name="capsule-save")
    wait(lambda: any('title: "新写的笔记"' in note and 'summary: "一句摘要"' in note and note.endswith("新笔记的正文")
                     for note in notes()), lambda: f"saved: {notes()}")
    wait(lambda: titles()[0] == "新写的笔记", lambda: f"the list shows {titles()}")
    window.fill("改过的正文", name="capsule-body")
    window.click(name="capsule-save")
    wait(lambda: any(note.endswith("改过的正文") for note in notes()), "changed note")
    window.fill("改过的", cls="capsule-search")
    lists("新写的笔记")
    window.click(name="capsule-delete")
    window.click(type="GtkButton", label="取消")
    window.click(name="capsule-delete")
    assert any(note.endswith("改过的正文") for note in notes()), "deleted without a confirmation"
    window.click(type="GtkButton", label="确认")
    wait(lambda: not any(note.endswith("改过的正文") for note in notes()), "deleted note")
    window.click(cls="capsule-search")
    desktop.key("ctrl+a", "BackSpace")
    wait(lambda: "公开旧笔记" in titles() and "新写的笔记" not in titles(), lambda: f"the list shows {titles()}")
    assert damaged.read_bytes() == before, "the damaged file was changed"

    # The kinds of resources, and what a file looks like.
    window.click(cls="capsule-module", label="资源")
    lists("公开图片", "公开文档", "公开文献", "公开技能")
    for name, title in (("文献", "公开文献"), ("文档", "公开文档"), ("Skills", "公开技能"), ("其他", "公开图片")):
        window.click(cls="capsule-filter", label=name)
        lists(title)
        window.click(cls="capsule-entry")
        window.one(text=title, type="GtkEntry")
        assert not window.nameless(), window.nameless()
        form = "capsule-resource-form"
        window.reveal(form, name="capsule-resource-preview")
        window.click(name="capsule-resource-preview")
        if name in ("文档", "Skills"):
            window.reveal(form, contains="公开文档的第一句话")
        else:
            window.reveal(form, name="capsule-resource-import")
            wait(lambda: any(row["box"][3] >= 200 and desktop.shows_color(row, PINK)
                             for row in window.find(type="GtkDrawingArea")), f"picture of {title}")

    # A skill and a video keep what this window does not know.
    window.click(cls="capsule-filter", label="Skills")
    window.click(cls="capsule-entry")
    window.reveal(form, up=True, name="capsule-resource-title")
    window.fill("改名的技能", name="capsule-resource-title")
    window.click(name="capsule-save")
    wait(lambda: 'title: "改名的技能"' in skill.read_text(), lambda: skill.read_text())
    window.gone(text="正在保存…")  # the modules wait for it
    lists("改名的技能")
    assert "capsule: skill\n" in skill.read_text() and 'x_public: "保留"' in skill.read_text(), skill.read_text()
    window.click(cls="capsule-module", label="捕获")
    window.click(cls="capsule-filter", label="图片")
    lists()
    window.click(cls="capsule-filter", label="视频")
    lists("公开视频")
    assert not window.nameless(), window.nameless()
    assert "capsule: video\n" in video.read_text() and 'x_public: "保留"' in video.read_text()


main(scenario)
