#!/usr/bin/env python3
"""Generate the pairing, envelope, settings-sync and clipboard-fetch test vectors.

Written against docs/protocols/*.md with the Python `cryptography` package. It
shares no code with the Swift implementation, so agreement between the two is
evidence that both follow the documents. Every input is fixed, and Ed25519 here
is deterministic (RFC 8032), so running it again must not change the files.

    python3 -m venv venv && venv/bin/pip install cryptography
    venv/bin/python docs/protocols/vectors/generate.py [--check]
"""

import base64
import hashlib
import hmac
import json
import pathlib
import struct
import sys

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

HERE = pathlib.Path(__file__).resolve().parent
NOW = 1_800_000_000
DAY = 86_400


def u8(v):
    return struct.pack(">B", v)


def u16(v):
    return struct.pack(">H", v)


def u32(v):
    return struct.pack(">I", v)


def u64(v):
    return struct.pack(">Q", v)


def lstr(v):
    raw = v.encode() if isinstance(v, str) else v
    return u16(len(raw)) + raw


def b64url(raw):
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode()


def hkdf(ikm, info, length=32):
    return HKDF(algorithm=hashes.SHA256(), length=length, salt=None, info=info).derive(ikm)


def raw_public(key):
    return key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)


def flip(raw, offset, mask=0x01):
    out = bytearray(raw)
    out[offset] ^= mask
    return bytes(out)


class Device:
    def __init__(self, first_byte, platform, name, seq):
        self.seed = bytes(range(first_byte, first_byte + 32))
        self.kex_seed = bytes(range(first_byte + 32, first_byte + 64))
        self.sign = Ed25519PrivateKey.from_private_bytes(self.seed)
        self.kex = X25519PrivateKey.from_private_bytes(self.kex_seed)
        self.sign_pub = raw_public(self.sign)
        self.kex_pub = raw_public(self.kex)
        self.id = hashlib.sha256(self.sign_pub).digest()[:16]
        self.platform, self.name, self.seq = platform, name, seq
        self.record = self.make_record()

    def make_record(self, kex_pub=None):
        body = (u8(1) + self.sign_pub + (kex_pub or self.kex_pub) + u64(self.seq)
                + lstr(self.platform) + lstr(self.name) + lstr(""))
        return body + self.sign.sign(b"xsime-device-record-v1\0" + body)

    def text_id(self):
        return base64.b32encode(self.id).decode().rstrip("=").lower()

    def dump(self):
        return {
            "device_id": self.text_id(), "sign_seed": self.seed.hex(), "sign_pub": self.sign_pub.hex(),
            "kex_priv": self.kex_seed.hex(), "kex_pub": self.kex_pub.hex(), "seq": self.seq,
            "platform": self.platform, "name": self.name, "signed_record": self.record.hex(),
        }


MAC = Device(0x00, "macos", "书房的 Mac", 3)
PHONE = Device(0x40, "ios", "测试 iPhone", 7)
OTHER = Device(0x80, "ios", "另一台 iPhone", 1)

# u = 0, u = 1 and a point of order 8: every scalar gives an all-zero secret.
LOW_ORDER = {
    "zero": bytes(32),
    "one": bytes([1]) + bytes(31),
    "order_eight": bytes.fromhex("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800"),
}

# --- envelope ---------------------------------------------------------------


def envelope_header(sender, recipient, mid, created, expires, eph_pub, version=1, magic=b"XSE"):
    return magic + u8(version) + mid + sender.id + recipient.id + u64(created) + u64(expires) + eph_pub


def envelope_key(shared, header, recipient):
    info = b"xsime-envelope-v1\0" + header[3:4] + header[68:100] + recipient.kex_pub + header[20:36] + header[36:52]
    return hkdf(shared, info)


def seal(sender, recipient, plaintext, mid, eph_seed, created=NOW, expires=NOW + 7 * DAY, version=1,
         header_after=None, eph_pub=None, shared=None):
    """`header_after` replaces the header once the body is encrypted, then the
    sender signs the result: a correct signature over a header that does not
    match the authenticated data."""
    eph = X25519PrivateKey.from_private_bytes(eph_seed)
    header = envelope_header(sender, recipient, mid, created, expires, eph_pub or raw_public(eph), version)
    if shared is None:
        shared = eph.exchange(X25519PublicKey.from_public_bytes(recipient.kex_pub))
    key = envelope_key(shared, header, recipient)
    ciphertext = ChaCha20Poly1305(key).encrypt(bytes(12), plaintext, header)
    if header_after:
        header = header_after(header)
    signature = sender.sign.sign(b"xsime-envelope-sig-v1\0" + header + ciphertext)
    return {"header": header, "shared": shared, "key": key, "ciphertext": ciphertext,
            "signature": signature, "envelope": header + ciphertext + signature}


def text_plain(text, title="", fmt=0):
    raw = text.encode() if isinstance(text, str) else text
    return u8(1) + u8(fmt) + lstr(title) + u32(len(raw)) + raw


def filled(plaintext):
    """Zero bytes up to a multiple of 256, so that the size does not give the kind away."""
    return plaintext + bytes(-len(plaintext) % 256)


def envelope_vectors():
    counter = [0]

    def fresh():
        counter[0] += 1
        label = b"xsime-vector-%d" % counter[0]
        return hashlib.sha256(label + b"-id").digest()[:16], hashlib.sha256(label + b"-eph").digest()

    key_message = (u8(6) + u32(2) + bytes(range(0xA0, 0xC0))
                   + u8(1) + lstr("settings") + lstr("shared") + u64(41)
                   + u8(1) + OTHER.id)
    plaintexts = [
        ("text", text_plain("你好，XSIME 👋\n第二行", "来自手机"),
         {"kind": "text", "title": "来自手机", "text": "你好，XSIME 👋\n第二行"}),
        ("text without a title", text_plain("a"), {"kind": "text", "title": "", "text": "a"}),
        ("accepted receipt", u8(2) + bytes(range(16)) + u8(1) + u8(0),
         {"kind": "receipt", "message_id": bytes(range(16)).hex(), "status": 1, "reason": 0}),
        ("rejected receipt", u8(2) + bytes(range(16)) + u8(2) + u8(1),
         {"kind": "receipt", "message_id": bytes(range(16)).hex(), "status": 2, "reason": 1}),
        ("text that fills its block", text_plain("b" * 248), {"kind": "text", "title": "", "text": "b" * 248}),
        ("hello", u8(3), {"kind": "hello"}),
        ("device removed", u8(4) + OTHER.id + u8(1), {"kind": "device_removed", "device": OTHER.id.hex(), "rotates": True}),
        ("sync key request", u8(5) + bytes(range(0x10, 0x20)), {"kind": "sync_key_request", "key_id": bytes(range(0x10, 0x20)).hex()}),
        ("sync key", key_message,
         {"kind": "sync_key", "generation": 2, "adk": bytes(range(0xA0, 0xC0)).hex(),
          "versions": [{"class": "settings", "object": "shared", "version": 41}], "removed": [OTHER.id.hex()]}),
    ]
    valid = []
    for name, plaintext, content in plaintexts:
        mid, eph_seed = fresh()
        plaintext = filled(plaintext)
        sealed = seal(PHONE, MAC, plaintext, mid, eph_seed)
        valid.append({"name": name, "id": mid.hex(), "eph_priv": eph_seed.hex(), "created_at": NOW,
                      "expires_at": NOW + 7 * DAY, "content": content, "plaintext": plaintext.hex(),
                      "shared": sealed["shared"].hex(), "key": sealed["key"].hex(), "envelope": sealed["envelope"].hex()})

    assert len(filled(text_plain("b" * 248))) == 256

    # Not known, and not an error either: whoever gets one changes nothing.
    ignored = []
    for name, status, reason in [("status zero", 0, 0), ("a status that is not defined yet", 3, 0), ("and a reason with it", 9, 7)]:
        ignored.append({"name": name, "envelope": seal(PHONE, MAC, filled(u8(2) + bytes(range(16)) + u8(status) + u8(reason)), *fresh())["envelope"].hex()})

    # Too long to store: rebuild it from the fields and compare the digest.
    mid, eph_seed = fresh()
    longest = seal(PHONE, MAC, filled(text_plain("字" * 21_845 + "a", "t" * 512)), mid, eph_seed)
    longest_text = {"id": mid.hex(), "eph_priv": eph_seed.hex(), "created_at": NOW, "expires_at": NOW + 7 * DAY,
                    "title": {"repeat": "t", "count": 512}, "text": {"repeat": "字", "count": 21_845, "then": "a"},
                    "unsigned_length": len(longest["envelope"]) - 64,
                    "unsigned_sha256": hashlib.sha256(longest["envelope"][:-64]).hexdigest()}

    mid, eph_seed = fresh()
    base = seal(PHONE, MAC, filled(text_plain("改一个字节就不能通过", "标题")), mid, eph_seed)
    good = base["envelope"]
    end_of_text = len(good) - 64
    invalid = []

    def bad(name, envelope, error, now=NOW, **extra):
        invalid.append({"name": name, "now": now, "error": error, "envelope": envelope.hex(), **extra})

    bad("empty", b"", "malformed")
    bad("one byte short of the minimum", good[:180], "malformed")
    bad("over the maximum", good, "malformed", pad_to=66_561)
    bad("wrong marker", flip(good, 0), "malformed")
    bad("addressed to another device", seal(PHONE, OTHER, text_plain("x"), *fresh())["envelope"], "not_for_me")
    bad("recipient byte changed", flip(good, 36), "not_for_me")
    bad("sender byte changed", flip(good, 20), "unknown_sender")
    bad("sender is not paired", seal(OTHER, MAC, text_plain("x"), *fresh())["envelope"], "unknown_sender")
    for name, offset in [("version", 3), ("id", 4), ("created_at", 59), ("expires_at", 67), ("eph_pub", 68),
                         ("eph_pub top bit", 99), ("first ciphertext byte", 100), ("tag", end_of_text - 1),
                         ("signature R", end_of_text), ("signature S", len(good) - 1)]:
        bad(f"{name} changed", flip(good, offset, 0x80 if "top" in name else 0x01), "bad_signature")
    bad("last byte cut off", good[:-1], "bad_signature")
    bad("one byte appended", good + b"\0", "bad_signature")
    bad("signed by another device", good[:-64] + OTHER.sign.sign(b"xsime-envelope-sig-v1\0" + good[:-64]), "bad_signature")
    bad("signature made for a device record", good[:-64] + PHONE.sign.sign(b"xsime-device-record-v1\0" + good[:-64]), "bad_signature")
    bad("expires before it was created",
        seal(PHONE, MAC, text_plain("x"), *fresh(), created=NOW, expires=NOW)["envelope"], "malformed")
    bad("created eleven minutes ahead",
        seal(PHONE, MAC, text_plain("x"), *fresh(), created=NOW + 660, expires=NOW + DAY)["envelope"], "from_future")
    bad("expired eleven minutes ago",
        seal(PHONE, MAC, text_plain("x"), *fresh(), created=NOW - DAY, expires=NOW - 660)["envelope"], "expired")
    bad("claims thirty days but only seven count",
        seal(PHONE, MAC, text_plain("x"), *fresh(), created=NOW - 7 * DAY - 660, expires=NOW + 23 * DAY)["envelope"], "expired")
    bad("largest timestamps",
        seal(PHONE, MAC, text_plain("x"), *fresh(), created=2**64 - 2, expires=2**64 - 1)["envelope"], "from_future")
    bad("unknown version, correctly signed",
        seal(PHONE, MAC, text_plain("x"), *fresh(), version=2)["envelope"], "unsupported_version")
    for name, point in LOW_ORDER.items():
        bad(f"low-order ephemeral key: {name}",
            seal(PHONE, MAC, text_plain("x"), *fresh(), eph_pub=point, shared=bytes(32))["envelope"], "bad_key")
    bad("id changed and signed again",
        seal(PHONE, MAC, text_plain("x"), *fresh(), header_after=lambda h: flip(h, 4))["envelope"], "undecryptable")
    bad("expiry changed and signed again",
        seal(PHONE, MAC, text_plain("x"), *fresh(), header_after=lambda h: flip(h, 67))["envelope"], "undecryptable")
    readdressed = seal(PHONE, OTHER, text_plain("x"), *fresh(), header_after=lambda h: h[:36] + MAC.id + h[52:])
    bad("readdressed to this device and signed again", readdressed["envelope"], "undecryptable")
    stolen = seal(OTHER, MAC, text_plain("x"), *fresh())
    relabelled = stolen["envelope"][:20] + PHONE.id + stolen["envelope"][36:-64]
    bad("another sender's ciphertext under this sender's name",
        relabelled + PHONE.sign.sign(b"xsime-envelope-sig-v1\0" + relabelled), "undecryptable")

    def content(name, plaintext, error="bad_content", fill=filled):
        bad(name, seal(PHONE, MAC, fill(plaintext), *fresh())["envelope"], error)

    def as_it_is(plaintext):
        return plaintext

    content("not filled up", text_plain("x"), fill=as_it_is)
    content("filled up one byte short", filled(text_plain("x"))[:-1], fill=as_it_is)
    content("filled up one byte too far", filled(text_plain("x")) + b"\0", fill=as_it_is)
    content("filled up with a whole block too many", filled(text_plain("x")) + bytes(256), fill=as_it_is)
    content("a full block and an empty one", text_plain("b" * 248) + bytes(256), fill=as_it_is)
    content("filled up with something else than zero", filled(text_plain("x"))[:-1] + b"\1", fill=as_it_is)
    content("unknown kind, not filled up", u8(200) + b"anything", fill=as_it_is)
    content("text with a trailing byte", text_plain("x") + b"\1")
    content("text cut short", text_plain("x" * 300)[:256])
    content("text length larger than the data", u8(1) + u8(0) + lstr("") + u32(2**32 - 1) + b"x")
    content("empty text", text_plain(""))
    content("text is not UTF-8", text_plain(b"\xc3\x28"))
    content("text has an overlong encoding", text_plain(b"\xc0\xaf"))
    content("title is not UTF-8", text_plain("x", b"\xff"))
    content("title of 513 bytes", text_plain("x", "t" * 513))
    content("receipt with a trailing byte", u8(2) + bytes(16) + u8(1) + u8(0) + b"\1")
    content("accepted receipt with a reason", u8(2) + bytes(16) + u8(1) + u8(1))
    content("rejected receipt without a reason", u8(2) + bytes(16) + u8(2) + u8(0))
    content("hello with a trailing byte", u8(3) + b"\1")
    content("device removed with an undefined flag", u8(4) + OTHER.id + u8(2))
    content("sync key request with a trailing byte", u8(5) + bytes(16) + b"\1")
    content("sync key with generation zero", u8(6) + u32(0) + bytes(32) + u8(0) + u8(0))
    content("sync key with a generation over the maximum", u8(6) + u32(2**31) + bytes(32) + u8(0) + u8(0))
    content("sync key with a version over the maximum",
            u8(6) + u32(1) + bytes(32) + u8(1) + lstr("settings") + lstr("shared") + u64(2**63) + u8(0))
    content("sync key with an invalid class name", u8(6) + u32(1) + bytes(32) + u8(1) + lstr("Settings") + lstr("shared") + u64(1) + u8(0))
    content("sync key with a trailing byte", key_message + b"\1")
    content("unknown text format", text_plain("x", fmt=1), "unsupported_content")
    content("unknown kind", u8(200) + b"anything", "unsupported_content")
    content("kind zero", u8(0), "unsupported_content")

    boundary = []
    for name, created, expires, now in [
        ("created ten minutes ahead", NOW + 600, NOW + DAY, NOW),
        ("expired ten minutes ago", NOW - DAY, NOW - 600, NOW),
        ("seven days old and claims thirty", NOW - 7 * DAY - 600, NOW + 23 * DAY, NOW),
    ]:
        mid, eph_seed = fresh()
        boundary.append({"name": name, "now": now,
                         "envelope": seal(PHONE, MAC, filled(text_plain("x")), mid, eph_seed, created, expires)["envelope"].hex()})
    return {
        "note": "Sent from phone to mac. `other` is a registered device that is not paired. CryptoKit randomizes "
                "Ed25519, so compare everything except the last 64 bytes, and check that these signatures verify. "
                "Where `pad_to` is given, append zero bytes up to that length.",
        "mac": MAC.dump(), "phone": PHONE.dump(), "other": OTHER.dump(), "now": NOW,
        "valid": valid, "ignored_receipts": ignored, "longest_text": longest_text, "accepted_at_the_limit": boundary, "invalid": invalid,
    }


# --- pairing ----------------------------------------------------------------

SECRET = bytes(range(0xC0, 0xE0))
SESSION = hkdf(SECRET, b"xsime-pair-session-v1\0", 16)
MAC_KEY = hkdf(SECRET, b"xsime-pair-mac-v1\0")


def pair_message(kind, sender, recipient, prev=bytes(32), reason=0, sent_at=NOW, record=None, session=SESSION,
                 mac_key=MAC_KEY, version=1, signer=None, tail=b"", prefix=b"xsime-pair-sig-v1\0"):
    record = record or sender.record
    body = (b"XSP" + u8(version) + u8(kind) + u8(reason) + session + sender.id + recipient.id + u64(sent_at) + prev
            + u16(len(record)) + record + tail)
    signed = body + (signer or sender).sign.sign(prefix + body)
    return signed + hmac.new(mac_key, signed, hashlib.sha256).digest()


def pairing_vectors():
    def remac(message):
        return message[:-32] + hmac.new(MAC_KEY, message[:-32], hashlib.sha256).digest()

    request = pair_message(1, PHONE, MAC)
    prev = hashlib.sha256(request).digest()
    accept = pair_message(2, MAC, PHONE, prev, sent_at=NOW + 5)
    raw_qr = u8(1) + SECRET + MAC.id
    qr = "XSIME-PAIR:" + b64url(raw_qr)
    invalid_qr = [
        ("wrong prefix", "xsime-pair:" + b64url(raw_qr), "malformed"),
        ("padded", qr + "==", "malformed"),
        ("trailing newline", qr + "\n", "malformed"),
        ("non-zero unused bits", qr[:-1] + chr(ord(qr[-1]) + 1), "malformed"),
        ("one byte short", "XSIME-PAIR:" + b64url(raw_qr[:-1]), "malformed"),
        ("one byte long", "XSIME-PAIR:" + b64url(raw_qr + b"\0"), "malformed"),
        ("standard base64 alphabet", "XSIME-PAIR:" + b64url(raw_qr).replace("-", "+").replace("_", "/"), "malformed"),
        ("unknown version", "XSIME-PAIR:" + b64url(u8(2) + raw_qr[1:]), "unsupported_version"),
    ]
    assert qr[-1] in "AEIMQUYcgkosw048" and ("-" in qr[11:] or "_" in qr)
    invalid = []

    def bad(name, step, message, error):
        invalid.append({"name": name, "receiver": step, "error": error, "message": message.hex()})

    # The computer receives requests.
    bad("empty", "mac", b"", "malformed")
    bad("over the maximum", "mac", request + bytes(1_025 - len(request)), "malformed")
    bad("wrong marker", "mac", flip(request, 0), "malformed")
    bad("unknown version", "mac", pair_message(1, PHONE, MAC, version=2), "unsupported_version")
    bad("an accept sent to the computer", "mac", pair_message(2, PHONE, MAC, prev), "malformed")
    bad("a request with a reason", "mac", pair_message(1, PHONE, MAC, reason=1), "malformed")
    bad("a request with a previous message", "mac", pair_message(1, PHONE, MAC, prev), "malformed")
    bad("a byte after the record", "mac", pair_message(1, PHONE, MAC, tail=b"\0"), "malformed")
    bad("last byte cut off", "mac", request[:-1], "malformed")
    bad("another session", "mac", pair_message(1, PHONE, MAC, session=bytes(16)), "wrong_session")
    bad("sent to another computer", "mac", pair_message(1, PHONE, OTHER), "wrong_device")
    bad("sent by this computer itself", "mac", pair_message(1, MAC, MAC), "wrong_device")
    bad("made with another secret", "mac", pair_message(1, PHONE, MAC, mac_key=bytes(32)), "bad_mac")
    for name, offset in [("sent_at", 61), ("record", 120), ("signature", len(request) - 40), ("mac", len(request) - 1)]:
        bad(f"{name} changed", "mac", flip(request, offset), "bad_mac")
    bad("another device's record", "mac", pair_message(1, PHONE, MAC, record=OTHER.record), "bad_record")
    bad("a record whose own signature is wrong", "mac",
        pair_message(1, PHONE, MAC, record=flip(PHONE.record, len(PHONE.record) - 1)), "bad_record")
    bad("a genuine record without its private key", "mac", pair_message(1, PHONE, MAC, signer=OTHER), "bad_signature")
    bad("signature made for an envelope", "mac", pair_message(1, PHONE, MAC, prefix=b"xsime-envelope-sig-v1\0"), "bad_signature")
    bad("signature changed, mac made again", "mac", remac(flip(request, len(request) - 40)), "bad_signature")
    for name, point in LOW_ORDER.items():
        bad(f"low-order agreement key: {name}", "mac",
            pair_message(1, PHONE, MAC, record=PHONE.make_record(point)), "bad_key")
    # The phone receives answers to `request`.
    bad("answers another request", "phone", pair_message(2, MAC, PHONE, hashlib.sha256(b"x").digest()), "wrong_session")
    bad("an accept with a reason", "phone", pair_message(2, MAC, PHONE, prev, reason=1), "malformed")
    bad("a decline without a reason", "phone", pair_message(3, MAC, PHONE, prev), "malformed")
    bad("the request sent back", "phone", request, "malformed")
    bad("answered by another device", "phone", pair_message(2, OTHER, PHONE, prev), "wrong_device")
    bad("made without the secret", "phone", pair_message(2, MAC, PHONE, prev, mac_key=bytes(32)), "bad_mac")
    bad("low-order agreement key", "phone",
        pair_message(2, MAC, PHONE, prev, record=MAC.make_record(LOW_ORDER["one"])), "bad_key")
    return {
        "note": "The phone scans the computer's code. CryptoKit randomizes Ed25519, so check that these messages are "
                "accepted, not that new ones are byte-identical.",
        "mac": MAC.dump(), "phone": PHONE.dump(), "other": OTHER.dump(), "now": NOW,
        "secret": SECRET.hex(), "qr": qr, "session": SESSION.hex(), "mac_key": MAC_KEY.hex(),
        "request": request.hex(), "accept": accept.hex(),
        # A reason that is not known counts as 1.
        "decline": [{"reason": r, "counts_as": r if r <= 4 else 1, "message": pair_message(3, MAC, PHONE, prev, reason=r, sent_at=NOW + 5).hex()}
                    for r in (1, 2, 3, 4, 9, 255)],
        "invalid_qr": [{"name": n, "qr": q, "error": e} for n, q, e in invalid_qr],
        "invalid": invalid,
    }


# --- settings sync ----------------------------------------------------------

ADK = bytes(range(0xA0, 0xC0))
NONCE = bytes(range(0x30, 0x3C))


def key_id(adk):
    return hkdf(adk, b"xsime-sync-key-id-v1\0", 16)


def class_key(adk, name):
    return hkdf(adk, b"xsime-sync-class-v1\0" + name.encode())


def sync_object(plaintext, version, adk=ADK, generation=2, cls="settings", obj="shared", nonce=NONCE, fmt=1):
    head = b"XSS" + u8(fmt) + u32(generation) + key_id(adk)
    aad = b"xsime-sync-object-v1\0" + head + lstr(cls) + lstr(obj) + u64(version)
    return head + nonce + ChaCha20Poly1305(class_key(adk, cls)).encrypt(nonce, plaintext, aad)


def item(name, modified, device, kind, value):
    raw = value if isinstance(value, bytes) else value.encode()
    return lstr(name) + u64(modified) + device + u8(kind) + u32(len(raw)) + raw


def items_plain(items, fmt=1, count=None):
    return u8(fmt) + u16(len(items) if count is None else count) + b"".join(items)


def item_json(name, modified, device, kind, value):
    raw = value if isinstance(value, bytes) else value.encode()
    return {"name": name, "modified_at": modified, "device": device.hex(), "type": kind, "value": raw.hex()}


def settings_vectors():
    T = NOW * 1_000
    rows = [
        ("habit/lingxi_wubi/full_shape", T, MAC.id, 1, b"\1"),
        ("habit/wubi86/ascii_punct", T + 1, PHONE.id, 0, b""),
        ("later/unknown", T + 2, PHONE.id, 9, b"\0\1\2"),
        ("translation/languages", T + 3, MAC.id, 2, "zh-Hans>en"),
        ("translation/speak", T + 4, PHONE.id, 1, b"\0"),
    ]
    plaintext = items_plain([item(*r) for r in rows])
    good = sync_object(plaintext, 7)
    valid = [
        {"name": "five items", "version": 7, "plaintext": plaintext.hex(), "items": [item_json(*r) for r in rows], "object": good.hex()},
        {"name": "no items", "version": 1, "plaintext": items_plain([]).hex(), "items": [], "object": sync_object(items_plain([]), 1).hex()},
    ]
    invalid = []

    def bad(name, obj, error, version=7, **extra):
        invalid.append({"name": name, "version": version, "error": error, "object": obj.hex(), **extra})

    bad("empty", b"", "malformed")
    bad("too short", good[:51], "malformed")
    bad("over the maximum", good, "malformed", pad_to=98_357)
    bad("wrong marker", flip(good, 0), "malformed")
    bad("unknown object version", sync_object(plaintext, 7, fmt=2), "unsupported_version")
    bad("generation zero", sync_object(plaintext, 7, generation=0), "malformed")
    bad("generation over the maximum", sync_object(plaintext, 7, generation=2**31), "malformed")
    bad("the largest generation", sync_object(plaintext, 7, generation=2**32 - 1), "malformed")
    bad("version over the maximum", sync_object(plaintext, 2**63), "malformed", 2**63)
    bad("another key", sync_object(plaintext, 7, adk=bytes(32)), "unknown_key")
    bad("key id changed", flip(good, 8), "unknown_key")
    bad("given a newer version number", good, "undecryptable", 8)
    bad("given an older version number", good, "undecryptable", 6)
    bad("generation changed", flip(good, 7), "undecryptable")
    bad("nonce changed", flip(good, 24), "undecryptable")
    bad("ciphertext changed", flip(good, 36), "undecryptable")
    bad("tag changed", flip(good, len(good) - 1), "undecryptable")
    bad("last byte cut off", good[:-1], "undecryptable")
    bad("one byte appended", good + b"\0", "undecryptable")
    bad("made for another class", sync_object(plaintext, 7, cls="phrases"), "undecryptable")
    bad("made for another object", sync_object(plaintext, 7, obj="other"), "undecryptable")

    def content(name, raw, error="bad_content"):
        bad(name, sync_object(raw, 7), error)

    a, b = item("a", 1, MAC.id, 1, b"\1"), item("b", 1, MAC.id, 1, b"\0")
    content("empty plaintext", b"")
    content("items out of order", items_plain([b, a]))
    content("an item twice", items_plain([a, a]))
    content("count too large", items_plain([a], count=2))
    content("count too small", items_plain([a, b], count=1))
    content("trailing byte", items_plain([a]) + b"\0")
    content("empty name", items_plain([item("", 1, MAC.id, 1, b"\1")]))
    content("name of 201 bytes", items_plain([item("n" * 201, 1, MAC.id, 1, b"\1")]))
    content("name is not UTF-8", items_plain([lstr(b"\xff") + a[3:]]))
    content("changed after the year 9999", items_plain([item("a", 253_402_300_800_000, MAC.id, 1, b"\1")]))
    content("yes-or-no value of two", items_plain([item("a", 1, MAC.id, 1, b"\2")]))
    content("yes-or-no value of two bytes", items_plain([item("a", 1, MAC.id, 1, b"\0\1")]))
    content("removed item with a value", items_plain([item("a", 1, MAC.id, 0, b"\1")]))
    content("text is not UTF-8", items_plain([item("a", 1, MAC.id, 2, b"\xff")]))
    content("text of 4,097 bytes", items_plain([item("a", 1, MAC.id, 2, b"x" * 4_097)]))
    content("unknown plaintext version", items_plain([a], fmt=2), "unsupported_version")

    low, high = sorted([MAC.id, PHONE.id])

    def merged(name, left, right, result):
        return {"name": name, "left": [item_json(*r) for r in left], "right": [item_json(*r) for r in right],
                "result": [item_json(*r) for r in result]}

    x, y = ("x", 5, low, 1, b"\0"), ("y", 9, high, 2, "v")
    merge = [
        merged("different items are joined", [x], [y], [x, y]),
        merged("the later change wins", [("x", 6, low, 1, b"\1")], [("x", 5, high, 1, b"\0")], [("x", 6, low, 1, b"\1")]),
        merged("the higher device wins a tie", [("x", 5, low, 1, b"\1")], [("x", 5, high, 1, b"\0")], [("x", 5, high, 1, b"\0")]),
        merged("a later removal wins", [("x", 5, low, 1, b"\1")], [("x", 6, low, 0, b"")], [("x", 6, low, 0, b"")]),
        merged("a later value replaces a removal", [("x", 7, high, 1, b"\1")], [("x", 6, low, 0, b"")], [("x", 7, high, 1, b"\1")]),
        merged("same time and device: higher type", [("x", 5, low, 1, b"\1")], [("x", 5, low, 2, "a")], [("x", 5, low, 2, "a")]),
        merged("same time, device and type: higher value", [("x", 5, low, 2, "ab")], [("x", 5, low, 2, "b")], [("x", 5, low, 2, "b")]),
        merged("unknown items survive", [("z", 1, low, 77, b"\xff")], [], [("z", 1, low, 77, b"\xff")]),
        merged("nothing on either side", [], [], []),
    ]
    return {
        "note": "Objects are at class `settings`, object `shared`, unless the name says otherwise. "
                "Where `pad_to` is given, append zero bytes up to that length.",
        "adk": ADK.hex(), "generation": 2, "key_id": key_id(ADK).hex(), "class": "settings", "object": "shared",
        "class_key": class_key(ADK, "settings").hex(), "other_class_key": {"class": "phrases", "key": class_key(ADK, "phrases").hex()},
        "nonce": NONCE.hex(), "valid": valid, "invalid": invalid, "merge": merge,
    }


# --- clipboard fetch ----------------------------------------------------------
# docs/architecture/clipboard-fetch.md

CLIP_MAX_ITEMS = 10
CLIP_MAX_TEXT = 65_536
# The largest content an envelope holds: (66,560 - 100 - 16 - 64) rounded down to whole blocks.
CLIP_MAX_PLAIN = 66_304

# The code points with the Unicode property White_Space. A text of nothing else is blank.
CLIP_BLANK = {*range(0x09, 0x0E), 0x20, 0x85, 0xA0, 0x1680, *range(0x2000, 0x200B), 0x2028, 0x2029, 0x202F, 0x205F, 0x3000}


def clip_request(max_items):
    return u8(7) + u8(max_items)


def clip_item(text, copied_at=0):
    raw = text.encode() if isinstance(text, str) else text
    return u64(copied_at) + u32(len(raw)) + raw


def clip_response(request, status, items=(), count=None):
    body = b"".join(clip_item(*item) for item in items)
    return u8(8) + request + u8(status) + u8(len(items) if count is None else count) + body


def clip_fit(offered, max_items):
    """What a computer answers with, of the texts it could give, in their order: the indices kept."""
    kept, seen, size = [], set(), 1 + 16 + 1 + 1
    for index, (text, _) in enumerate(offered):
        raw = text.encode()
        if all(ord(c) in CLIP_BLANK for c in text) or len(raw) > CLIP_MAX_TEXT or text in seen:
            continue
        if len(kept) == min(max_items, CLIP_MAX_ITEMS) or size + 12 + len(raw) > CLIP_MAX_PLAIN:
            break
        kept.append(index)
        seen.add(text)
        size += 12 + len(raw)
    return kept


def clipboard_vectors():
    counter = [0]

    def fresh():
        counter[0] += 1
        label = b"xsime-clipboard-vector-%d" % counter[0]
        return hashlib.sha256(label + b"-id").digest()[:16], hashlib.sha256(label + b"-eph").digest()

    asked = hashlib.sha256(b"xsime-clipboard-vector-request").digest()[:16]
    refusals = {1: "off", 2: "not_paired", 3: "busy", 4: "stale", 5: "unavailable"}
    two = [("https://xsime.com/下载", NOW - 30), ("第一行\n第二行 👋", 0)]
    messages = [
        ("request for ten", PHONE, MAC, clip_request(10), {"kind": "clipboard_request", "max_items": 10}),
        ("request for one", PHONE, MAC, clip_request(1), {"kind": "clipboard_request", "max_items": 1}),
        ("two texts, one with its time", MAC, PHONE, clip_response(asked, 0, two),
         {"kind": "clipboard_response", "request": asked.hex(), "status": 0,
          "items": [{"text": text, "copied_at": at} for text, at in two]}),
        ("nothing to give", MAC, PHONE, clip_response(asked, 0),
         {"kind": "clipboard_response", "request": asked.hex(), "status": 0, "items": []}),
        ("ten texts", MAC, PHONE, clip_response(asked, 0, [("第 %d 条" % n, NOW - n) for n in range(10)]),
         {"kind": "clipboard_response", "request": asked.hex(), "status": 0,
          "items": [{"text": "第 %d 条" % n, "copied_at": NOW - n} for n in range(10)]}),
    ]
    for status, name in refusals.items():
        messages.append((f"refused: {name}", MAC, PHONE, clip_response(asked, status),
                         {"kind": "clipboard_response", "request": asked.hex(), "status": status, "refusal": name, "items": []}))
    valid = []
    for name, sender, recipient, plaintext, content in messages:
        mid, eph_seed = fresh()
        plaintext = filled(plaintext)
        sealed = seal(sender, recipient, plaintext, mid, eph_seed)
        valid.append({"name": name, "from": sender.platform, "id": mid.hex(), "eph_priv": eph_seed.hex(), "created_at": NOW,
                      "expires_at": NOW + 7 * DAY, "content": content, "plaintext": plaintext.hex(),
                      "shared": sealed["shared"].hex(), "key": sealed["key"].hex(), "envelope": sealed["envelope"].hex()})

    # A reason a later version gives. It reads as a refusal without a known reason.
    unknown = []
    for status in (6, 255):
        unknown.append({"name": f"status {status}", "from": "macos", "status": status,
                        "envelope": seal(MAC, PHONE, filled(clip_response(asked, status)), *fresh())["envelope"].hex()})

    # The longest answer there is: one text of the largest size. Rebuild it and compare the digest.
    mid, eph_seed = fresh()
    longest = seal(MAC, PHONE, filled(clip_response(asked, 0, [("字" * 21_845 + "a", NOW)])), mid, eph_seed)
    assert len(longest["envelope"]) <= 66_560
    longest_answer = {"id": mid.hex(), "eph_priv": eph_seed.hex(), "created_at": NOW, "expires_at": NOW + 7 * DAY,
                      "request": asked.hex(), "copied_at": NOW, "text": {"repeat": "字", "count": 21_845, "then": "a"},
                      "unsigned_length": len(longest["envelope"]) - 64,
                      "unsigned_sha256": hashlib.sha256(longest["envelope"][:-64]).hexdigest()}

    invalid = []

    def bad(name, sender, recipient, plaintext, error="bad_content"):
        invalid.append({"name": name, "from": sender.platform, "now": NOW, "error": error,
                        "envelope": seal(sender, recipient, filled(plaintext), *fresh())["envelope"].hex()})

    # Content that stops early reads on into the zeros that fill it up, as everywhere in the envelope:
    # a request without its number asks for none, which is refused; an answer without its count gives nothing.
    bad("request for none", PHONE, MAC, clip_request(0))
    bad("request for eleven", PHONE, MAC, clip_request(11))
    bad("request without a number", PHONE, MAC, u8(7))
    bad("request with a trailing byte", PHONE, MAC, clip_request(10) + b"\1")
    bad("refusal with a text", MAC, PHONE, clip_response(asked, 1, [("x", 0)]))
    bad("refusal with a count and no text", MAC, PHONE, clip_response(asked, 1, count=1))
    bad("eleven texts", MAC, PHONE, clip_response(asked, 0, [("%d" % n, 0) for n in range(11)]))
    bad("fewer texts than counted", MAC, PHONE, clip_response(asked, 0, [("x", 0)], count=2))
    bad("more texts than counted", MAC, PHONE, clip_response(asked, 0, [("x", 0), ("y", 0)], count=1))
    bad("empty text", MAC, PHONE, clip_response(asked, 0, [("", 0)]))
    bad("text is not UTF-8", MAC, PHONE, clip_response(asked, 0, [(b"\xc3\x28", 0)]))
    bad("text length larger than the data", MAC, PHONE, u8(8) + asked + u8(0) + u8(1) + u64(0) + u32(2**32 - 1) + b"x")
    bad("answer with a trailing byte", MAC, PHONE, clip_response(asked, 0, [("x", 0)]) + b"\1")

    # One byte over the limit for a text, in an envelope that is otherwise good: `bad_content`.
    # Too long to store: seal it from the fields, with the sender's key from `mac`.
    mid, eph_seed = fresh()
    too_long = seal(MAC, PHONE, filled(clip_response(asked, 0, [("a" * (CLIP_MAX_TEXT + 1), 0)])), mid, eph_seed)
    assert len(too_long["envelope"]) <= 66_560
    oversize_text = {"id": mid.hex(), "eph_priv": eph_seed.hex(), "created_at": NOW, "expires_at": NOW + 7 * DAY,
                     "request": asked.hex(), "copied_at": 0, "text": {"repeat": "a", "count": CLIP_MAX_TEXT + 1},
                     "error": "bad_content", "unsigned_length": len(too_long["envelope"]) - 64,
                     "unsigned_sha256": hashlib.sha256(too_long["envelope"][:-64]).hexdigest()}

    def spec(text):
        if len(text) > 64 and text == text[0] * len(text):
            return {"repeat": text[0], "count": len(text)}
        if len(text) > 64 and text[:-1] == text[0] * (len(text) - 1):
            return {"repeat": text[0], "count": len(text) - 1, "then": text[-1]}
        return {"text": text}

    def fit(name, max_items, texts):
        offered = [(text, NOW - index) for index, text in enumerate(texts)]
        kept = clip_fit(offered, max_items)
        answer = filled(clip_response(asked, 0, [offered[index] for index in kept]))
        assert len(answer) <= CLIP_MAX_PLAIN
        return {"name": name, "max_items": max_items, "offered": [dict(spec(text), copied_at=at) for text, at in offered],
                "kept": kept, "plaintext_length": len(answer), "plaintext_sha256": hashlib.sha256(answer).hexdigest()}

    # The long ones stay under 20,000 characters however a platform counts them: a computer leaves
    # out longer texts by its own count, which is no part of these vectors.
    first, rest = "甲" * 15_000, "乙" * 7_087
    assert 19 + 12 + len(first.encode()) + 12 + len(rest.encode()) == CLIP_MAX_PLAIN
    fitting = [
        fit("all of them", 10, ["甲", "乙", "丙"]),
        fit("as many as were asked for", 2, ["甲", "乙", "丙", "丁", "戊"]),
        fit("never more than ten", 10, ["%d" % n for n in range(12)]),
        fit("empty and blank texts are left out and not counted", 2, ["", " \n\t", "甲", "\u3000", "乙", "丙"]),
        fit("a text over the limit is left out, the rest follows", 10, ["a" * (CLIP_MAX_TEXT + 1), "甲", "乙"]),
        fit("the same text is given once", 10, ["甲", "乙", "甲", "丙"]),
        fit("the list ends at the first text that does not fit", 10, ["甲" * 10_000, "乙" * 10_000, "丙" * 10_000, "丁"]),
        fit("exactly full", 10, [first, rest]),
        fit("one byte too many", 10, [first, rest + "a"]),
    ]
    assert fitting[7]["kept"] == [0, 1] and fitting[7]["plaintext_length"] == CLIP_MAX_PLAIN and fitting[8]["kept"] == [0]
    assert fitting[6]["kept"] == [0, 1]
    return {
        "note": "Kinds 7 and 8 of the envelope's content: docs/architecture/clipboard-fetch.md. A request goes from phone to "
                "mac, an answer from mac to phone; `from` says which. Envelopes are made and compared as in envelope-v1.json. "
                "`fitting` is the rule for what a computer answers with, on the texts it could give: `kept` are indices "
                "into `offered`, and `plaintext_*` describe the filled-up content of the answer to `request`.",
        "mac": MAC.dump(), "phone": PHONE.dump(), "now": NOW, "request": asked.hex(),
        "limits": {"max_items": CLIP_MAX_ITEMS, "max_text_bytes": CLIP_MAX_TEXT, "max_plaintext_bytes": CLIP_MAX_PLAIN,
                   "fresh_seconds": 120, "service_lifetime_seconds": 120, "min_interval_seconds": 2, "wait_seconds": 8},
        "refusals": {name: status for status, name in refusals.items()},
        "valid": valid, "unknown_refusals": unknown, "longest_answer": longest_answer, "oversize_text": oversize_text,
        "invalid": invalid, "fitting": fitting,
    }


def main():
    check, failed = "--check" in sys.argv[1:], False
    for name, build in [("pairing-v1.json", pairing_vectors), ("envelope-v1.json", envelope_vectors),
                        ("settings-sync-v1.json", settings_vectors), ("clipboard-fetch-v1.json", clipboard_vectors)]:
        text = json.dumps(build(), ensure_ascii=False, indent=1) + "\n"
        path = HERE / name
        if check:
            same = path.exists() and path.read_text(encoding="utf-8") == text
            print(f"{name}: {'unchanged' if same else 'DIFFERENT'}")
            failed |= not same
        else:
            path.write_text(text, encoding="utf-8")
            print(f"{name}: {len(text)} bytes")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
