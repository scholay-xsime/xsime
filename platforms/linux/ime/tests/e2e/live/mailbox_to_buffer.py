"""加入 Buffer, pressed in the real Mailbox window, ends in the text field of another program.

A letter with only the 邮箱 module on, a receipt that came through the local
gateway, and an AI answer of a conversation. What the Buffer holds stays when
the message is deleted. The gateway is the one of the live add-on.
"""
import http.client
import json
from pathlib import Path
import socket

from live_desktop import HERE, main, wait

MAIL = "builtin.mailbox.mail"
LETTER = "mail-row-0A1B2C3D-4E5F-4A6B-8C7D-9E0F1A2B3C4D/11"


def scenario(desktop):
    with socket.create_server(("127.0.0.1", 0)) as free:
        port = free.getsockname()[1]
    claude = desktop.home / ".local/bin/claude"
    claude.parent.mkdir(parents=True)
    claude.symlink_to(HERE.parents[3] / "runtime/tests/claude_fixture.py")
    (desktop.home / "fixture-mode").write_text("chat-text")
    desktop.run(desktop.build / "rimes-mail-fixture", desktop.user)
    desktop.configure(gatewayPort=port)
    desktop.modules(MAIL)
    desktop.fcitx()
    host = desktop.host()
    mailbox = desktop.program("rimes-mailbox")
    buffer = desktop.program("rimes-buffer")

    def send(*blocks):
        """Open the Buffer over the host; every Return sends one block, a line break is one."""
        desktop.activate("^RIMES GTK host$")
        desktop.open("alt+shift+b")
        for block in blocks:
            before = host()
            if block.strip():
                buffer.one(contains=block)
            desktop.key("Return")
            wait(lambda: host() == before + block, lambda: f"after {before!r} and {block!r} the host holds {host()!r}")

    def join():
        """加入 Buffer, once the message is there and marked as read."""
        mailbox.one(label="加入 Buffer", type="GtkButton")
        mailbox.gone(cls="mailbox-unread")
        mailbox.click(label="加入 Buffer", type="GtkButton")
        mailbox.one(contains="已加入 Buffer")

    def delete():
        mailbox.click(label="删除会话")
        mailbox.click(label="删除", type="GtkButton")

    # A letter. Only 邮箱 is on, and the shortcut still opens the window.
    desktop.open("alt+shift+m")
    mailbox.click(name=LETTER)
    mailbox.one(name="mail-reader", contains="邮件正文第一行")
    assert not mailbox.nameless(), mailbox.nameless()
    mailbox.click(name="mail-buffer")
    mailbox.one(name="mail-feedback", contains="已加入 Buffer")
    send("邮件正文第一行。", "\n", "邮件第二行。")

    # A receipt through the gateway of the live add-on.
    def gateway():
        return json.loads(desktop.run(desktop.build / "rimes-gateway", "--status"))

    def receive(text, title, source="public-fixture"):
        client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        client.request("POST", "/v1/inbound", json.dumps({"text": text, "source": source, "title": title}),
                       {"Authorization": "Bearer " + (desktop.user / "gateway/token").read_text().strip(),
                        "Content-Type": "application/json"})
        with client.getresponse() as answer:
            answer.read()
            return answer.status

    def threads():
        return json.loads((desktop.user / "mailbox/mailbox.json").read_text())["threads"]

    desktop.modules(MAIL, "builtin.mailbox.inbox", "builtin.mailbox.chat")
    wait(lambda: gateway()["state"] == "running", lambda: f"gateway: {gateway()}", 15)
    assert receive("收件正文第一行。", "公开收件") == 200
    desktop.activate("^Mailbox$")
    mailbox.click(name="mailbox-nav-inbox")
    mailbox.click(type="GtkButton", label="公开收件")
    join()
    delete()
    wait(lambda: not threads(), "deleted receipt")
    send("收件正文第一行。")

    # An answer of a conversation.
    desktop.activate("^Mailbox$")
    mailbox.click(name="mailbox-nav-chat")
    mailbox.click(cls="combo")
    mailbox.click(contains="Claude Code")
    mailbox.click(name="mailbox-composer-input")
    desktop.paste("公开的问题")
    mailbox.click(name="mailbox-send")
    join()
    assert not mailbox.nameless(), mailbox.nameless()
    delete()
    wait(lambda: not threads(), "deleted conversation")
    send("公开🙂。", "\n", "\n", "第二句。")

    # The gateway: this computer only, sources can be blocked, a flood is refused.
    listening = [line.split()[1] for line in Path("/proc/net/tcp").read_text().splitlines()[1:] if line.split()[3] == "0A"]
    assert f"0100007F:{port:04X}" in listening and f"00000000:{port:04X}" not in listening, listening
    assert not any(line.split()[1].endswith(f":{port:04X}") for line in Path("/proc/net/tcp6").read_text().splitlines()[1:])
    desktop.run(desktop.build / "rimes-gateway", "--block-source", "http:public-fixture")
    # New settings restart the listener: a call in between is cut off and asked again.
    wait(lambda: receive("被屏蔽的收件", "公开收件") == 403, "blocked source")
    wait(lambda: receive("别的来源", "别的来源", "other-fixture") == 200, "other source")
    desktop.run(desktop.build / "rimes-gateway", "--unblock-source", "http:public-fixture")
    wait(lambda: receive("恢复的收件", "公开收件") == 200, "allowed source")
    assert not any("被屏蔽" in json.dumps(thread, ensure_ascii=False) for thread in threads())

    def flood():
        clients = [http.client.HTTPConnection("127.0.0.1", port, timeout=5) for _ in range(8)]
        for client in clients:
            client.request("GET", "/v1/health")
        answers = [client.getresponse() for client in clients]
        for answer, client in zip(answers, clients):
            answer.read()
            client.close()
        return next((answer for answer in answers if answer.status == 429), None)

    assert wait(flood, "429").getheader("Retry-After")


main(scenario)
