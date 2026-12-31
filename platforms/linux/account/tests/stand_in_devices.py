"""The devices of the account at the stand-in service: who they are, what waits for them, and the
settings they share. It says what the contract of the real one says, as `ContractSite` in the tests
of Shared/ServiceCore does. What the devices send each other is sealed: nothing here can read it.
"""
import base64
import collections
import hashlib
import json
import select
import struct
import time
from urllib.parse import parse_qs, urlsplit

ROUTES = ("/api/account/device", "/api/relay/", "/api/storage/", "/api/account/events")


def decoded(text):
    return base64.urlsafe_b64decode(text + "=" * (-len(text) % 4))


def moment(seconds):
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(seconds))


class Refused(Exception):
    def __init__(self, status, code, **more):
        super().__init__(code)
        self.status, self.answer = status, {"error": {"code": code, "message": code, **more}}


class Devices:
    """`site.lock` is held in every call but `stream`."""

    def __init__(self, site):
        self.site = site
        self.records, self.of, self.removed = {}, {}, set()  # device: (sign-in, record, seen); sign-in: device
        self.waiting, self.receipts = collections.defaultdict(list), 0
        self.epoch, self.objects = 1, {}
        self.streams = {}  # sign-in: [event, …] of its one connection
        self.last = None  # what was sent last
        self.ack_waits = None  # an event: until it is set, nobody can say that something has arrived

    def tell(self, event, device=None):
        for sign_in, events in self.streams.items():
            if device is None or self.of.get(sign_in) == device:
                events.append(event)

    def end(self, sign_in, reason="signed_out"):
        device = self.of.pop(sign_in, None)
        if device and self.records.get(device, (None,))[0] == sign_in:
            del self.records[device]
            self.waiting.pop(device, None)
        if sign_in in self.streams:
            self.streams[sign_in].append(("end", {"reason": reason}))
        self.tell(("devices", {}))

    def drop_connections(self):
        for events in self.streams.values():
            events.append(None)

    def answer(self, route, body, sign_in):
        method, _, target = route.partition(" ")
        url = urlsplit(target)
        query = {name: values[0] for name, values in parse_qs(url.query).items()}
        try:
            return 200, self.handle(f"{method} {url.path}", body, query, sign_in)
        except Refused as refusal:
            return refusal.status, refusal.answer

    def handle(self, route, body, query, sign_in):
        mine = self.of.get(sign_in)
        if mine:
            self.records[mine] = (*self.records[mine][:2], time.time())
        if route == "POST /api/account/device":
            record = decoded(body["signedRecord"])
            device = base64.b32encode(hashlib.sha256(record[1:33]).digest()[:16]).decode().rstrip("=").lower()
            if device in self.removed:
                raise Refused(409, "account_device_removed")
            if mine not in (None, device):
                raise Refused(409, "account_device_bound")
            old = self.records.get(device)
            if old:
                if old[0] == sign_in and old[1][:-64] == record[:-64]:
                    return {"device": {}}
                before, now = (struct.unpack(">Q", one[65:73])[0] for one in (old[1], record))
                if now <= before:
                    raise Refused(409, "account_device_stale", seq=str(before))
                if old[0] != sign_in:
                    self.site.end_sign_in(old[0])
            self.records[device], self.of[sign_in] = (sign_in, record, time.time()), device
            self.tell(("devices", {}))
            return {"device": {}}
        if route == "GET /api/account/devices":
            rows = sorted(self.records.items(), key=lambda row: (row[0] != mine, -row[1][2]))
            return {"account": "stand-in", "devices": [{"deviceId": device, "signedRecord": base64.urlsafe_b64encode(record).decode().rstrip("="),
                                                        "lastSeenAt": moment(seen), "current": device == mine} for device, (_, record, seen) in rows]}
        if route == "POST /api/account/devices/remove":
            there = self.records.get(body["deviceId"])
            if there:
                self.removed.add(body["deviceId"])
                self.site.end_sign_in(there[0], "device_removed")
            return {"removed": bool(there)}
        if route.partition(" ")[2].startswith("/api/relay/"):
            return self.relay(route, body, query, mine)
        return self.storage(route, body, query)

    def relay(self, route, body, query, mine):
        if not mine:
            raise Refused(409, "relay_device_required")
        now = time.time()
        if route == "POST /api/relay/send":
            if not self.site.membership:
                raise Refused(403, "relay_membership_required")
            if body["to"] not in self.records:
                raise Refused(404, "relay_recipient_unknown")
            waiting = self.waiting[body["to"]]
            if not any((one["id"], one["from"]) == (body["id"], mine) for one in waiting):
                self.receipts += 1
                waiting.append({"receipt": str(self.receipts), "id": body["id"], "from": mine, "ciphertext": body["ciphertext"], "sentAt": moment(now),
                                "expiresAt": body.get("expiresAt", moment(now + 7 * 86400))})
                self.last = waiting[-1]
                self.tell(("relay", {"waiting": True}), body["to"])
            return {"id": body["id"], "stored": True, "expiresAt": waiting[-1]["expiresAt"]}
        if route == "GET /api/relay/inbox":
            rows = [one for one in self.waiting[mine] if int(one["receipt"]) > int(query.get("after", 0))]
            return {"envelopes": rows[:50], "more": len(rows) > 50}
        if route == "POST /api/relay/ack":
            if self.ack_waits and not self.ack_waits.is_set():
                raise Refused(503, "unavailable")
            self.waiting[mine] = [one for one in self.waiting[mine] if one["receipt"] not in body["receipts"]]
            return {"deleted": len(body["receipts"])}
        raise Refused(404, "not_found")

    def storage(self, route, body, query):
        if not self.site.membership and route != "POST /api/storage/reset":
            raise Refused(403, "storage_membership_required")
        if route == "GET /api/storage/changes":
            changes = [{"collection": name, "id": identity, "version": version, "deleted": False, "ciphertext": data}
                       for (name, identity), (version, data) in self.objects.items() if name == query["collection"]]
            return {"epoch": self.epoch, "cursor": "1", "more": False, "changes": changes}
        if body.get("epoch") != self.epoch:
            raise Refused(409, "storage_epoch_changed", epoch=self.epoch)
        if route == "POST /api/storage/reset":
            self.objects.clear()
            self.epoch += 1
            self.tell(("storage", {}))
            return {"epoch": self.epoch, "cursor": "0"}
        if route == "POST /api/storage/write":
            [entry] = body["writes"]
            key = entry["collection"], entry["id"]
            version, data = self.objects.get(key, (0, None))
            result = {"collection": key[0], "id": key[1]}
            if entry["base"] != version:
                result |= {"error": "storage_conflict", "current": {"version": version, "deleted": False, "ciphertext": data}}
            else:
                self.objects[key] = version + 1, entry["ciphertext"]
                result["version"] = version + 1
                self.tell(("storage", {}))
            return {"epoch": self.epoch, "results": [result]}
        raise Refused(404, "not_found")

    def stream(self, request, sign_in):
        """The connection on which the service says that something waits. A second one ends the first."""
        events = [("ready", {})]
        with self.site.lock:
            if sign_in in self.streams:
                self.streams[sign_in].append(("end", {"reason": "replaced"}))
            self.streams[sign_in] = events
        request.send_response(200)
        request.send_header("Content-Type", "text/event-stream")
        request.end_headers()
        try:
            while not select.select([request.connection], [], [], 0.03)[0]:
                while events:
                    event = events.pop(0)
                    if event is None:
                        return
                    request.wfile.write(f"event: {event[0]}\ndata: {json.dumps(event[1])}\n\n".encode())
                    request.wfile.flush()
                    if event[0] == "end":
                        return
        finally:
            with self.site.lock:
                if self.streams.get(sign_in) is events:
                    del self.streams[sign_in]
