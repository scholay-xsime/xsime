#!/usr/bin/env python3
"""Two computers, one cloud folder: the real CapsuleService and the real helper.

Each computer is a process with its own XDG folders. Contents are invented.
"""
import json
import os
import re
import shutil
import signal
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

DEVICE, HELPER, HANGING = sys.argv[1:4]


def until(what, condition, seconds=20):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = condition()
        if value:
            return value
        time.sleep(0.03)
    raise AssertionError("timed out: " + what)


def alive(pid):
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def tree(path):
    """What is there now. A helper may be at work: a file on its way gets its real name between the list and the reading."""
    found = {}
    for file in sorted(Path(path).rglob("*")):
        try:
            if file.is_file():
                found[str(file.relative_to(path))] = file.read_bytes()
        except FileNotFoundError:
            pass
    return found


class Computer:
    def __init__(self, root, name, helper=HELPER, **more):
        self.home = Path(root) / name
        self.data = self.home / "data"
        for folder in (self.home, self.data, self.home / "run", self.home / "config"):
            folder.mkdir(mode=0o700, exist_ok=True)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("RIMES_", "XDG_"))}
        self.env.update(HOME=str(self.home), XDG_DATA_HOME=str(self.data), XDG_CONFIG_HOME=str(self.home / "config"),
                        XDG_CACHE_HOME=str(self.home / "cache"), XDG_RUNTIME_DIR=str(self.home / "run"),
                        RIMES_CAPSULE_HEADLESS="1", RIMES_CAPSULE_SYNC=helper, RIMES_CAPSULE_SYNC_EVERY_MS="600", **more)
        self.library = self.data / "rimes/capsule"
        self.settings = self.data / "rimes/capsule-sync"
        self.process = None

    def start(self):
        self.process = subprocess.Popen([DEVICE, "serve"], env=self.env, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, text=True, bufsize=1)
        assert self.process.stdout.readline() == "ready\n"
        return self

    def say(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()
        return self.process.stdout.readline().strip()

    def ask(self, **request):
        return json.loads(self.say(json.dumps(request)))

    def status(self):
        return self.ask(op="status")["sync"]

    def store(self, *arguments, ok=True):
        done = subprocess.run([DEVICE, "store", *arguments], env=self.env, capture_output=True, text=True, timeout=60)
        if ok:
            assert done.returncode == 0, done.stderr
            return json.loads(done.stdout)
        assert done.returncode == 1, done.stdout
        return done.stderr

    def titles(self):
        return sorted(item["title"] for item in self.store("list"))

    def choose(self, folder):
        before = self.status()["request"]
        assert self.ask(op="folder", path=str(folder))["ok"]
        return until("an answer", lambda: (s := self.status())["request"] > before and s)

    def synced_after(self, moment=None):
        moment = int(time.time()) if moment is None else moment
        self.ask(op="now")
        return until("a finished pass", lambda: (s := self.status())["phase"] == "synced" and s["syncedAt"] >= moment and s)

    def helpers(self):
        if self.process is None or self.process.poll() is not None:
            return []
        found = Path(f"/proc/{self.process.pid}/task/{self.process.pid}/children").read_text().split()
        return [int(pid) for pid in found if alive(int(pid))]

    def quit(self, seconds=5):
        if self.process is None:
            return 0
        started = time.monotonic()
        if self.process.poll() is None:
            self.process.stdin.write("quit\n")
            self.process.stdin.flush()
        assert self.process.wait(seconds) in (0, -signal.SIGKILL)
        self.process.stdin.close()
        self.process.stdout.close()
        self.process = None
        return time.monotonic() - started


class Window:
    """What rimes-capsule is to the input method: a client of its socket."""

    def __init__(self, computer):
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.connect(str(computer.home / "run/rimes-capsule.sock"))
        self.socket.settimeout(0.05)
        self.bytes, self.snapshot = b"", {}

    def send(self, **command):
        body = json.dumps({"v": 1, **command}).encode()
        self.socket.sendall(self.order(len(body)) + body)

    @staticmethod
    def order(length):
        return struct.pack(">I", length)

    def read(self):
        try:
            self.bytes += self.socket.recv(1 << 20)
        except TimeoutError:
            pass
        while len(self.bytes) >= 4:
            length = struct.unpack(">I", self.bytes[:4])[0]
            if len(self.bytes) < 4 + length:
                break
            self.snapshot = json.loads(self.bytes[4:4 + length])
            self.bytes = self.bytes[4 + length:]
        return self.snapshot

    def cards(self):
        return sorted(card["title"] for card in self.read().get("cards", []))


class CloudFolder(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="xsime-sync-"))
        self.computers = []
        self.cloud = self.root / "Drive/Capsule"
        self.cloud.mkdir(parents=True)

    def tearDown(self):
        for computer in self.computers:
            computer.quit()
        time.sleep(0.2)
        shutil.rmtree(self.root, ignore_errors=True)

    def computer(self, name, start=True, **more):
        made = Computer(self.root, name, **more)
        self.computers.append(made)
        return made.start() if start else made

    def pair(self):
        a, b = self.computer("a"), self.computer("b")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        self.assertEqual(b.choose(self.cloud)["error"], "")
        b.synced_after()
        return a, b

    def test_off_at_first_and_nothing_changes(self):
        a = self.computer("a", start=False)
        a.store("seed")
        a.store("put", "购物", "牛奶\n面包")
        before = tree(a.library)
        a.start()
        time.sleep(1.5)
        status = a.status()
        self.assertEqual((status["phase"], status["configured"]), ("unconfigured", False))
        self.assertEqual(a.helpers(), [])
        self.assertFalse(a.settings.exists())
        self.assertEqual(tree(a.library), before)
        self.assertFalse((a.library / "conflicts").exists())
        a.ask(op="now")
        a.ask(op="off")
        self.assertFalse(a.settings.exists())

    def test_refused_folders_leave_sync_off(self):
        a = self.computer("a", start=False)
        for name in ("桌面", "文稿", "收到的"):
            (a.home / name).mkdir()
        (a.home / "config/user-dirs.dirs").write_text(
            'XDG_DESKTOP_DIR="$HOME/桌面"\nXDG_DOCUMENTS_DIR="$HOME/文稿"\nXDG_DOWNLOAD_DIR="$HOME/收到的"\n')
        a.store("put", "一", "一")
        a.start()
        full = self.root / "Drive/旅行照片"
        full.mkdir()
        (full / "海边.jpg").write_bytes(b"x")
        readonly = self.root / "Drive/只读"
        readonly.mkdir(mode=0o500)
        link = self.root / "Drive/link"
        link.symlink_to(self.cloud)
        for folder, words in ((a.home / "桌面", "子文件夹"), (a.home / "文稿", "子文件夹"),
                              (a.home / "收到的", "子文件夹"), (a.home, "本机 Capsule"), (Path("/"), "本机 Capsule"),
                              (a.library, "本机 Capsule"), (full, "请选择空文件夹"), (readonly, "不可写"),
                              (link, "符号链接"), (self.root / "Drive/没有", "普通目录")):
            answer = a.choose(folder)
            self.assertIn(words, answer["error"], folder)
            self.assertFalse(answer["configured"])
        self.assertEqual(sorted(p.name for p in full.iterdir()), ["海边.jpg"])
        self.assertFalse((a.settings / "config-v1.json").exists())
        until("the helper to leave", lambda: not a.helpers())
        self.assertEqual(a.status()["phase"], "unconfigured")
        self.assertEqual(a.choose(self.cloud)["error"], "")

    def test_two_computers_without_a_window(self):
        a, b = self.pair()
        choice = a.settings / "config-v1.json"
        self.assertEqual(stat.S_IMODE(choice.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(a.settings.stat().st_mode), 0o700)
        self.assertEqual(json.loads(choice.read_text())["folderPath"], str(self.cloud))
        self.assertEqual(a.status()["folder"], "Capsule")
        note = a.store("put", "食谱", "面粉 500 克")
        until("the note on b", lambda: "食谱" in b.titles())
        # b's window is open and must show changes it did not make.
        window = Window(b)
        self.addCleanup(window.socket.close)
        window.send(op="manage")
        until("b's window", lambda: "食谱" in window.cards())
        self.assertIn(window.snapshot["sync"]["phase"], ("synced", "syncing"))
        a.store("put", "书单", "三本")
        until("the open list to grow", lambda: "书单" in window.cards())
        identity = next(item["id"] for item in note if item["title"] == "食谱")
        old = next(item["revision"] for item in b.store("list") if item["id"] == identity)
        a.store("edit", identity, "面粉 600 克")
        until("the edit on b", lambda: any(item["content"] == "面粉 600 克" for item in b.store("list")))
        # Someone who opened it before the sync cannot write over it unseen.
        b.store("edit", identity, "面粉 400 克", old, ok=False)
        self.assertTrue(any(item["content"] == "面粉 600 克" for item in b.store("list")))
        b.store("remove", identity)
        until("the deletion on a", lambda: "食谱" not in a.titles())
        until("the open list to shrink", lambda: "食谱" not in window.cards())

    def test_both_sides_edited_while_apart(self):
        a, b = self.pair()
        a.store("put", "计划", "第一版")
        until("the note on b", lambda: "计划" in b.titles())
        identity = next(item["id"] for item in b.store("list") if item["title"] == "计划")
        b.say("lock")
        a.store("edit", identity, "甲的修改")
        a.synced_after()
        b.store("edit", identity, "乙的修改")
        b.say("unlock")
        status = until("the conflict", lambda: (s := b.status())["conflicts"] and s)
        self.assertIn("保留 1 个冲突", status["message"])
        kept = b"".join(tree(self.cloud / "v1/conflicts").values()).decode()
        texts = {item["content"] for item in b.store("list") if item["id"] == identity}
        self.assertEqual(texts, {"甲的修改"})
        self.assertIn("乙的修改", kept)

    def test_passwords_and_local_paths_stay_here(self):
        a = self.computer("a", start=False)
        skill = self.root / "私有技能目录"
        skill.mkdir()
        a.store("password", "银行登录", "- 密码：never-leaves-this-device")
        a.store("put", "整理技能", str(skill), "skill")
        a.store("put", "论文项目", str(skill), "project")
        listed = a.store("put", "普通笔记", "可以同步")
        # A password written into the ordinary folder by hand or an old version.
        plain = next(p for p in (a.library / "entries").glob("*.md") if "普通笔记" in p.read_text())
        forged = "72696d65-7300-4000-8000-0000000000aa"
        text = plain.read_text().replace(plain.stem, forged).replace("可以同步", "forged-secret-body")
        self.assertIn("\ncapsule: note\n", text)
        (plain.parent / f"{forged}.md").write_text(text.replace("\ncapsule: note\n", "\ncapsule: password\n"))
        os.chmod(plain.parent / f"{forged}.md", 0o600)
        a.start()
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        a.store("put", "第二条", "也可以同步")
        until("the second note", lambda: b"\xe7\xac\xac\xe4\xba\x8c\xe6\x9d\xa1" in b"".join(tree(self.cloud).values()))
        names, everything = " ".join(tree(self.cloud)), b"".join(tree(self.cloud).values())
        self.assertIn("可以同步".encode(), everything)
        for secret in ("never-leaves-this-device", "银行登录", "forged-secret-body", "整理技能", "论文项目",
                       "私有技能目录", str(a.home)):
            self.assertNotIn(secret.encode(), everything, secret)
        secrets = [p for p in a.library.rglob("*") if p.is_file() and re.search("key|password", str(p.relative_to(a.library)))]
        self.assertTrue(secrets, "the vault should exist")
        for path in secrets:
            self.assertNotIn(path.name, names)
            self.assertNotIn(path.read_bytes(), everything)
        # Nothing was taken away here either.
        self.assertIn("forged-secret-body", (plain.parent / f"{forged}.md").read_text())
        self.assertLessEqual({item["id"] for item in listed}, {item["id"] for item in a.store("list")})

    def test_killed_in_the_middle(self):
        a, b = self.pair()
        # The first kill is certainly in the middle: some notes arrived, some did not.
        def arrived():
            return b"".join(tree(self.cloud).values()).count('title: "甲 '.encode())
        a.say("lock")
        a.store("many", "甲", "150")
        b.store("many", "乙", "150")
        a.say("unlock")
        until("the first notes", arrived)
        for pid in a.helpers():
            os.kill(pid, signal.SIGKILL)
        until("the helper to be gone", lambda: not a.helpers())
        self.assertLess(arrived(), 150)
        kills = 0
        for turn in range(12):
            victim = (a, b)[turn % 2]
            victim.ask(op="now")
            time.sleep(0.02 + 0.03 * turn)
            for pid in victim.helpers():
                os.kill(pid, signal.SIGKILL)
                kills += 1
            if turn % 3 == 0:
                victim.process.kill()
                victim.process.wait()
                victim.process.stdin.close()
                victim.process.stdout.close()
                victim.start()
        self.assertGreater(kills, 6)
        expected = sorted([f"甲 {i}" for i in range(150)] + [f"乙 {i}" for i in range(150)])
        def both():
            for computer in (a, b):
                computer.ask(op="now")
            return [t for t in a.titles() if t[0] in "甲乙"] == expected == [t for t in b.titles() if t[0] in "甲乙"]
        until("both complete", both, 60)
        self.assertEqual(a.synced_after()["conflicts"], 0)
        self.assertEqual(b.synced_after()["conflicts"], 0)
        self.assertEqual({i["id"]: i["content"] for i in a.store("list")}, {i["id"]: i["content"] for i in b.store("list")})

    def test_drive_not_mounted(self):
        a = self.computer("a")
        a.store("many", "条目", "5")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        kept = a.titles()
        away = self.root / "Drive/away"
        self.cloud.rename(away)
        status = until("the missing folder", lambda: (s := a.status())["phase"] == "unavailable" and s)
        self.assertIn("不在本机", status["message"])
        a.quit()
        self.cloud.mkdir()  # the empty mount point
        a.start()
        until("the empty mount point", lambda: a.status()["phase"] == "unavailable")
        self.assertEqual(list(self.cloud.iterdir()), [])
        self.assertEqual(a.titles(), kept)
        a.store("put", "离线写的", "稍后上传")
        self.cloud.rmdir()
        away.rename(self.cloud)
        until("the drive again", lambda: a.status()["phase"] == "synced")
        until("the offline note", lambda: "离线写的".encode() in b"".join(tree(self.cloud).values()))
        self.assertEqual(a.titles(), sorted(kept + ["离线写的"]))

    def test_locked_screen(self):
        a = self.computer("a")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        a.say("lock")
        self.assertFalse(a.ask(op="now")["ok"])
        self.assertFalse(a.ask(op="folder", path=str(self.cloud))["ok"])
        time.sleep(0.3)
        a.store("put", "锁屏时写的", "正文")
        before = tree(self.cloud)
        time.sleep(1.8)  # three periods
        self.assertEqual(tree(self.cloud), before)
        a.say("unlock")
        until("the note after unlocking", lambda: "锁屏时写的".encode() in b"".join(tree(self.cloud).values()))

    def test_turning_off(self):
        a = self.computer("a")
        a.store("put", "一", "一")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        cloud, notes = tree(self.cloud), a.store("list")
        a.ask(op="off")
        until("sync to end", lambda: a.status()["phase"] == "unconfigured" and not a.helpers())
        self.assertFalse((a.settings / "config-v1.json").exists())
        self.assertEqual(tree(self.cloud), cloud)
        self.assertEqual(a.store("list"), notes)
        a.store("put", "二", "二")
        a.quit()
        a.start()
        time.sleep(1.5)
        self.assertEqual(tree(self.cloud), cloud)
        self.assertEqual(a.helpers(), [])
        # The same folder can be chosen again and goes on where it stopped.
        self.assertEqual(a.choose(self.cloud)["error"], "")
        self.assertEqual(a.synced_after()["conflicts"], 0)

    def test_restart_and_a_damaged_choice(self):
        a = self.computer("a")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        a.quit()
        a.store("put", "关机前", "正文")
        a.start()
        until("the pass after a restart", lambda: "关机前".encode() in b"".join(tree(self.cloud).values()))
        a.quit()
        choice = a.settings / "config-v1.json"
        choice.write_text("{ damaged")
        a.store("put", "之后", "正文")
        a.start()
        status = until("the damaged choice", lambda: (s := a.status())["phase"] == "failed" and s)
        self.assertIn("重新选择文件夹", status["message"])
        time.sleep(1)
        self.assertEqual(choice.read_text(), "{ damaged")
        self.assertNotIn("之后".encode(), b"".join(tree(self.cloud).values()))
        self.assertEqual(a.choose(self.cloud)["error"], "")
        until("the next note", lambda: "之后".encode() in b"".join(tree(self.cloud).values()))

    def test_helper_ends_unexpectedly(self):
        a = self.computer("a")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        os.kill(a.helpers()[0], signal.SIGKILL)
        until("the helper to be gone", lambda: not a.helpers())
        self.assertTrue(a.status()["configured"])
        a.store("put", "新的", "正文")
        until("the helper to return by itself", lambda: "新的".encode() in b"".join(tree(self.cloud).values()))

    def test_helper_not_installed(self):
        a = self.computer("a", helper="/nonexistent/rimes-capsule-sync")
        self.assertIn("无法启动", a.choose(self.cloud)["error"])
        self.assertEqual(a.status()["phase"], "unconfigured")

    def test_hanging_folder(self):
        flag = self.root / "hang"
        a = self.computer("a", helper=HANGING, XSIME_TEST_HANG=str(flag),
                          # Only here: a busy machine is silent for a second too.
                          RIMES_CAPSULE_SYNC_QUIET_MS="1000")
        a.store("put", "一", "一")
        self.assertEqual(a.choose(self.cloud)["error"], "")
        a.synced_after()
        flag.write_text(str(self.cloud))
        until("the silence to be noticed", lambda: "没有响应" in a.status()["message"])
        # Capsule itself goes on: every answer is immediate.
        window = Window(a)
        self.addCleanup(window.socket.close)
        for index in range(5):
            started = time.monotonic()
            window.send(op="manage")
            window.send(op="search", text=f"x{index}")
            until("the search", lambda: window.read().get("query") == f"x{index}", 5)
            self.assertLess(time.monotonic() - started, 1)
        window.send(op="search", text="")
        a.store("put", "二", "二")
        until("the new note in the list", lambda: "二" in window.cards(), 5)
        # Another folder can be chosen although the first one still hangs.
        other = self.root / "Drive/Other"
        other.mkdir()
        self.assertEqual(a.choose(other)["error"], "")
        until("the other folder", lambda: "二".encode() in b"".join(tree(other).values()))
        flag.write_text(str(other))
        until("the silence again", lambda: "没有响应" in a.status()["message"])
        flag.unlink()
        until("the way back by itself", lambda: a.status()["phase"] == "synced")
        flag.write_text(str(other))
        until("the silence once more", lambda: "没有响应" in a.status()["message"])
        helpers = a.helpers()
        self.assertLess(a.quit(), 1)
        until("no helper left behind", lambda: not any(alive(pid) for pid in helpers), 5)
        # A folder that hangs while it is being chosen gets an answer too.
        a.start()
        a.ask(op="off")
        until("sync to end", lambda: a.status()["phase"] == "unconfigured", 5)
        self.assertFalse((a.settings / "config-v1.json").exists())
        self.assertIn("没有响应", a.choose(other)["error"])
        self.assertFalse(a.status()["configured"])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], "-v", *sys.argv[4:]])
