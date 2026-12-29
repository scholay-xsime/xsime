"""A stand-in for the service on this computer, for tests: signing in, the account and 犀术AI.

It follows the tests of Shared/ServiceCore (FakeSite). The real one is tried by hand, with the
practice service that its README names.
"""
import base64
import hashlib
import json
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, urlsplit

PASSWORD = "stand-in-password"
MEMBER = {"plan": "member", "until": None, "entitlements": ["ai", "relay", "sync"]}


def sse(*events):
    return "".join(f"data: {json.dumps(event, ensure_ascii=False)}\n\n" for event in events)


def delta(text, kind="text"):
    return {"type": "content_block_delta", "delta": {"type": f"{kind}_delta", kind: text}}


END = ({"type": "message_delta", "delta": {"stop_reason": "end_turn"}}, {"type": "message_stop"})


class Site:
    def __init__(self):
        self.lock = threading.RLock()
        self.membership, self.improve, self.windows = MEMBER, True, None
        self.remaining, self.ai_off, self.ai_silent = 298, False, False
        self.has_password = True
        self.codes, self.tokens = {}, {}  # code: challenge; access and refresh token: sign-in
        self.paths, self.asked, self.lost, self.forgotten, self.deleted = [], [], 0, 0, False
        self.answers = []  # what 犀术AI says next: (status, [piece, …]); a number is a pause
        self.port = None
        self.open()

    @property
    def address(self):
        return f"http://127.0.0.1:{self.port}"

    def open(self):
        site = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                site.serve(self, {})

            def do_POST(self):
                site.serve(self, json.loads(self.rfile.read(int(self.headers["Content-Length"]))))

        self.server = ThreadingHTTPServer(("127.0.0.1", self.port or 0), Handler)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, args=(0.05,), daemon=True).start()

    def close(self):
        """Nobody can be reached any more, as without a network."""
        self.server.shutdown()
        self.server.server_close()

    def agree(self, page, state=None, error=None):
        """What the page does when the user has signed in: the address it sends the browser to."""
        url = urlsplit(page)
        query = {name: values[0] for name, values in parse_qs(url.query).items()}
        assert url.path == "/account/authorize/" and query["client_id"] == "xsime" and query["code_challenge_method"] == "S256"
        code = secrets.token_urlsafe(16)
        self.codes[code] = query["code_challenge"]
        answer = f"error={error}" if error else f"code={code}"
        return f"{query['redirect_uri']}?{answer}&state={quote(state or query['state'], safe='')}"

    def end_sign_ins(self):
        with self.lock:
            self.tokens.clear()

    def account(self):
        account = {"email": "reader@example.test", "identities": []} if self.has_password else \
            {"email": None, "identities": [{"platform": "linuxdo", "label": "neo"}]}
        if self.membership:
            account["membership"] = self.membership
        if self.improve is not None:
            account["improve"] = self.improve
        return account

    def issue(self):
        access, refresh = (f"stand-in-{kind}-{secrets.token_hex(12)}" for kind in ("access", "refresh"))
        self.tokens = {access: "access", refresh: "refresh"}
        return 201, {"tokenType": "Bearer", "accessToken": access, "expiresIn": 3600, "refreshToken": refresh, "account": self.account()}

    def serve(self, request, body):
        with self.lock:
            route = f"{request.command} {request.path}"
            self.paths.append(route)
            bearer = (request.headers.get("Authorization") or "").removeprefix("Bearer ")
            is_asked = route == "POST /api/ai/v1/messages" and "messages" in body
            answer = self.answer(route, body, self.tokens.get(bearer) == "access")
            if is_asked and answer is None:
                self.asked.append(body)
                answer = self.answers.pop(0)
        status, content = answer
        try:
            if isinstance(content, dict):
                content = json.dumps(content, ensure_ascii=False).encode()
                request.send_response(status)
                request.send_header("Content-Type", "application/json")
                request.send_header("Content-Length", str(len(content)))
                request.end_headers()
                request.wfile.write(content)
                return
            request.send_response(status)
            request.send_header("Content-Type", "text/event-stream")
            request.end_headers()
            for piece in content:
                if isinstance(piece, (int, float)):
                    time.sleep(piece)
                else:
                    request.wfile.write(piece.encode())
                    request.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            self.lost += 1

    def answer(self, route, body, is_signed_in):
        def refuse(status, code):
            return status, {"error": {"code": code, "message": code}}

        if route == "POST /api/account/token":
            if body["grantType"] == "authorization_code":
                challenge = self.codes.pop(body["code"], None)
                given = base64.urlsafe_b64encode(hashlib.sha256(body["codeVerifier"].encode()).digest()).rstrip(b"=").decode()
                return self.issue() if challenge == given else refuse(400, "account_grant_invalid")
            return self.issue() if self.tokens.get(body["refreshToken"]) == "refresh" else refuse(400, "account_grant_invalid")
        if route == "POST /api/account/token/revoke":
            self.tokens.clear()
            return 200, {"signedIn": False}
        if not is_signed_in:
            return refuse(401, "account_token_invalid")
        if route == "GET /api/account/me":
            return 200, {"account": self.account(), "client": {"id": "xsime"}}
        if route == "POST /api/account/improve":
            self.improve = body["agree"]
            return 201, {"improve": self.improve}
        if route == "POST /api/account/delete":
            if body["password"] != PASSWORD:
                return refuse(403, "account_wrong_password")
            self.tokens.clear()
            self.deleted = True
            return 201, {"deleted": True, "signedIn": False, "account": None}
        if route == "GET /api/ai/session":
            if self.ai_silent:
                return refuse(503, "upstream")
            if self.ai_off:
                return refuse(403, "service_unavailable")
            session = {"signedIn": True, "limit": 300, "remaining": self.remaining, "models": ["fast"], "defaultModel": "fast"}
            if self.windows:
                session["windows"] = self.windows
            return 200, session
        if route == "POST /api/ai/v1/messages":
            if "messages" in body:
                return None
            self.forgotten += 1
            return 200, {"conversations": "deleted"}
        return refuse(404, "not_found")
