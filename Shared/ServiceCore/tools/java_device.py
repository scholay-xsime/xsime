#!/usr/bin/env python3
"""The commands of `device.cpp` for a device that runs in Java, over the calls of `ServiceBridge`.

  java_device.py <java and its arguments, as one word> <library> <http://127.0.0.1:port> <folder> <platform> <name>

`tests/android/java/…/JavaDevice.java` is the Java side. It is always an Android device.
"""
import json
import os
import shlex
import subprocess
import sys
import threading

java, library, service, folder, _, name = sys.argv[1:7]
process = subprocess.Popen([*shlex.split(java), "org.scholay.xsime.service.JavaDevice", library, service, folder, name],
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1)
changed, printing, answers, last = threading.Event(), threading.Lock(), {}, {}
arrived = threading.Condition()
count = 0
settings_file = os.path.join(folder, "settings.json")


def show(word, value):
    with printing:
        if word in last and last[word] == value:
            return
        last[word] = value
        print(word, json.dumps(value, ensure_ascii=False), flush=True)


def read():
    for line in process.stdout:
        word, _, value = line.rstrip("\n").partition(" ")
        if word == "changed":
            changed.set()
        elif word == "page":
            show("page", value)
        elif word == "settings":
            show("settings", {key: flag for key, flag in json.loads(value).items() if flag is not None})
        elif word == "text":
            show_texts()
        elif word.isdigit():
            with arrived:
                answers[int(word)] = json.loads(value)
                arrived.notify_all()
    os._exit(0)


def begin(call, **arguments):
    global count
    with arrived:
        count += 1
        number = count
    process.stdin.write(f"{number} {call} {json.dumps(arguments, ensure_ascii=False)}\n")
    process.stdin.flush()
    return number


def end(number):
    with arrived:
        arrived.wait_for(lambda: number in answers)
        answer = answers.pop(number)
    if "error" in answer:
        show("failed", answer["error"]["message"])
    return answer.get("result")


def ask(call, **arguments):
    return end(begin(call, **arguments))


def show_texts():
    path = os.path.join(folder, "inbox.txt")
    lines = open(path, encoding="utf-8").read().splitlines() if os.path.exists(path) else []
    show("texts", [{"from": one["deviceName"], "title": one["title"], "text": one["text"]} for one in map(json.loads, lines)])


showing = threading.Lock()


def show_state():
    with showing:
        state = ask("state")
        account, devices = state["account"], state["devices"]
        if account["loaded"]:
            show("account", {"signedIn": account["phase"] == "signedIn", "name": account["name"] or "", "member": account["membership"] is not None,
                             "error": (account["error"] or {}).get("message", "")})
        if devices["loaded"]:
            show("signed-in", devices["signedIn"])
            show("may", {"send": devices["canSend"], "sync": devices["canSync"]})
            show("devices", [{key: one[key] for key in ("name", "platform", "status")} for one in devices["devices"] + devices["unpaired"]])
            show("transfers", [one["state"] for one in devices["transfers"]])
            show("pairing", {key: devices["pairing"][key] for key in ("state", "code", "name")} | {"error": devices["pairing"]["failure"] or ""})
            show("sync", {"state": {"upToDate": "up-to-date", "waitingForKey": "waiting-for-key"}.get(devices["sync"]["state"], devices["sync"]["state"]),
                          "error": devices["sync"]["text"] if devices["sync"]["state"] == "failed" else ""})
            show("problem", devices["problem"] or "")


def follow():
    while True:
        changed.wait()
        changed.clear()
        show_state()


def main():
    threading.Thread(target=read, daemon=True).start()
    threading.Thread(target=follow, daemon=True).start()
    show_texts()
    show("settings", {key: flag for key, flag in json.load(open(settings_file, encoding="utf-8")).items() if flag is not None} if os.path.exists(settings_file) else {})
    ask("load")
    if ask("wasUsed"):
        ask("start")
    show("ready", True)
    done, signing = 0, None
    simple = {"signout": "signOut", "account": "refreshAccount", "devices": "showDevices", "refresh": "refresh", "wake": "start", "rest": "stop",
              "show": "showCode", "allow": "allowPairing", "decline": "declinePairing", "close": "closePairing"}
    for line in sys.stdin:
        command, _, rest = line.rstrip("\n").partition(" ")
        if command == "quit":
            break
        if command in simple:
            ask(simple[command])
        elif command == "signin":
            signing = begin("signIn")
        elif command == "answer":
            ask("answer", address=rest)
            end(signing)
            ask("showDevices")
        elif command == "scan":
            ask("scan", text=rest)
        elif command == "send":
            for device in ask("state")["devices"]["recipients"]:
                ask("send", text=rest, device=device, title="试一试")
        elif command == "remove":
            for device in ask("state")["devices"]["devices"]:
                if device["name"] == rest:
                    ask("remove", device=device["id"])
        elif command == "rename":
            ask("rename", name=rest)
        elif command == "set":
            setting, _, value = rest.rpartition(" ")
            flags = {**last["settings"], setting: value == "on"}
            with open(settings_file + ".next", "w", encoding="utf-8") as file:
                json.dump(flags, file, separators=(",", ":"))
            os.replace(settings_file + ".next", settings_file)
            show("settings", flags)
            ask("settingsChanged")
        elif command == "sync":
            if rest in ("on", "off"):
                ask("setSync", on=rest == "on")
            else:
                ask({"now": "syncNow", "reset": "resetSync", "clear": "clearSync"}[rest])
        elif command == "ask":
            show("answer", ask("ask", instruction="回答", source=rest))
        show_state()
        done += 1
        show("done", done)
    process.stdin.write("quit\n")
    process.stdin.flush()
    process.wait(20)


main()
