package site

// What the apps hold a service to is tested by the apps' own suites, run against
// this server (see ../../README.md). These tests cover what those cannot reach:
// the rules for tokens whose answer was lost, who may register, what the owner
// does from the command line, and what survives a restart.

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"encoding/json"
	"io"
	"net/http"
	"net/http/cookiejar"
	"net/http/httptest"
	"net/url"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/config"
	"github.com/scholay-xsime/xsime/server/internal/identity"
)

type world struct {
	t      *testing.T
	site   *Site
	origin string
	dir    string
	server *httptest.Server
}

func start(t *testing.T, registration string) *world {
	t.Helper()
	w := &world{t: t, dir: t.TempDir()}
	w.server = httptest.NewUnstartedServer(nil)
	w.origin = "http://" + w.server.Listener.Addr().String()
	w.open(registration)
	w.server.Start()
	t.Cleanup(w.server.Close)
	return w
}

// open opens the data again, as a restart does.
func (w *world) open(registration string) {
	db, err := Open(context.Background(), filepath.Join(w.dir, "server.db"))
	if err != nil {
		w.t.Fatal(err)
	}
	w.t.Cleanup(func() { db.Close() })
	w.site = New(config.Config{Origin: w.origin, DataDir: w.dir, Registration: registration}, db)
	w.server.Config.Handler = w.site.Handler()
}

// later moves the server's clock on.
func (w *world) later(by time.Duration) {
	w.site.mu.Lock()
	defer w.site.mu.Unlock()
	w.site.ahead += by
}

type answer struct {
	status int
	body   map[string]any
}

func (a answer) code() string {
	refusal, _ := a.body["error"].(map[string]any)
	code, _ := refusal["code"].(string)
	return code
}

func (a answer) text(name string) string {
	text, _ := a.body[name].(string)
	return text
}

func (w *world) call(client *http.Client, method, path, token string, headers map[string]string, body any) answer {
	w.t.Helper()
	var reader io.Reader
	if body != nil {
		raw, _ := json.Marshal(body)
		reader = bytes.NewReader(raw)
	}
	request, _ := http.NewRequest(method, w.origin+path, reader)
	if token != "" {
		request.Header.Set("Authorization", "Bearer "+token)
	}
	for name, value := range headers {
		request.Header.Set(name, value)
	}
	response, err := client.Do(request)
	if err != nil {
		w.t.Fatal(err)
	}
	defer response.Body.Close()
	a := answer{status: response.StatusCode, body: map[string]any{}}
	raw, _ := io.ReadAll(response.Body)
	json.Unmarshal(raw, &a.body)
	return a
}

// app is a call the way an app makes it.
func (w *world) app(method, path, token string, body any) answer {
	return w.call(http.DefaultClient, method, path, token, nil, body)
}

// browser is somebody on the server's pages.
type browser struct {
	w      *world
	client *http.Client
	csrf   string
}

func (w *world) browser() *browser {
	jar, _ := cookiejar.New(nil)
	b := &browser{w: w, client: &http.Client{Jar: jar}}
	b.csrf = b.get("/api/account/session").text("csrf")
	return b
}

func (b *browser) get(path string) answer {
	return b.w.call(b.client, "GET", path, "", nil, nil)
}

func (b *browser) post(path string, body any) answer {
	return b.w.call(b.client, "POST", path, "", map[string]string{"Origin": b.w.origin, "X-RSSD-CSRF": b.csrf}, body)
}

const password = "a practice password"

// signIn lets the app in through the page and trades the code for tokens.
func (b *browser) signIn() answer {
	b.w.t.Helper()
	verifier := random(32)
	proof := sha256.Sum256([]byte(verifier))
	asked := map[string]any{"clientId": clientID, "redirectUri": redirectURI, "codeChallenge": b64.EncodeToString(proof[:]), "codeChallengeMethod": "S256", "state": "s1"}
	if a := b.post("/api/account/authorize/check", asked); a.status != 201 {
		b.w.t.Fatalf("check: %v", a)
	}
	callback, err := url.Parse(b.post("/api/account/authorize", asked).text("callback"))
	if err != nil || callback.Scheme != "xsime" || callback.Query().Get("state") != "s1" {
		b.w.t.Fatalf("callback: %v", callback)
	}
	return b.w.app("POST", "/api/account/token", "", map[string]any{"grantType": "authorization_code", "code": callback.Query().Get("code"),
		"codeVerifier": verifier, "clientId": clientID, "redirectUri": redirectURI, "deviceName": "测试"})
}

// account registers one and returns a browser that is signed in to it.
func (w *world) account(email string) *browser {
	w.t.Helper()
	b := w.browser()
	if a := b.post("/api/account/register", map[string]any{"email": email, "password": password}); a.status != 201 {
		w.t.Fatalf("register: %v", a)
	}
	return b
}

func (w *world) refresh(token string) answer {
	return w.app("POST", "/api/account/token", "", map[string]any{"grantType": "refresh_token", "refreshToken": token, "clientId": clientID})
}

func (w *world) record(private ed25519.PrivateKey, seq uint64) string {
	r := identity.Record{SignPub: private.Public().(ed25519.PublicKey), Seq: seq, Platform: "linux", Name: "测试电脑"}
	signed, err := r.Sign(private)
	if err != nil {
		w.t.Fatal(err)
	}
	return b64.EncodeToString(signed)
}

func expect(t *testing.T, what string, got, want any) {
	t.Helper()
	if got != want {
		t.Errorf("%s: got %v, want %v", what, got, want)
	}
}

func TestWhoMayRegister(t *testing.T) {
	w := start(t, "code")
	code, err := w.site.RegistrationCode()
	if err != nil || len(code) != 14 {
		t.Fatalf("code %q: %v", code, err)
	}
	b := w.browser()
	one := map[string]any{"email": "One@Example.test", "password": password}
	expect(t, "without the code", b.post("/api/account/register", one).code(), "account_registration_code")
	one["code"] = "AAAA-BBBB-CCCC"
	expect(t, "a wrong code", b.post("/api/account/register", one).code(), "account_registration_code")
	one["code"] = " " + strings.ToLower(code) + " "
	expect(t, "the code, as somebody types it", b.post("/api/account/register", one).status, 201)
	expect(t, "signed in by it", b.get("/api/account/session").body["signedIn"], true)

	other := w.browser()
	one["code"] = code
	expect(t, "the address again", other.post("/api/account/register", one).code(), "account_email_taken")
	expect(t, "a short password", other.post("/api/account/register", map[string]any{"email": "two@example.test", "password": "short", "code": code}).code(), "account_weak_password")
	expect(t, "not an address", other.post("/api/account/register", map[string]any{"email": "two", "password": password, "code": code}).code(), "account_invalid_email")
	expect(t, "a wrong password", other.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": "not this one"}).code(), "account_wrong_credentials")
	expect(t, "nobody", other.post("/api/account/sign-in", map[string]any{"email": "nobody@example.test", "password": password}).code(), "account_wrong_credentials")
	expect(t, "the right one", other.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password}).status, 201)

	// The same code after a restart; and a server that is closed takes nobody.
	w.open("closed")
	again, _ := w.site.RegistrationCode()
	expect(t, "the code is kept", again, code)
	expect(t, "closed", w.browser().post("/api/account/register", map[string]any{"email": "three@example.test", "password": password, "code": code}).code(), "account_registration_closed")
}

func TestAPageOfAnotherSiteChangesNothing(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	body := map[string]any{"current": password, "password": "another password"}
	expect(t, "no token of the page", w.call(b.client, "POST", "/api/account/password", "", map[string]string{"Origin": w.origin}, body).code(), "account_page_expired")
	expect(t, "from another origin", w.call(b.client, "POST", "/api/account/password", "", map[string]string{"Origin": "https://elsewhere.example", "X-RSSD-CSRF": b.csrf}, body).code(), "account_page_expired")
	expect(t, "no cookie", w.call(http.DefaultClient, "POST", "/api/account/password", "", map[string]string{"Origin": w.origin, "X-RSSD-CSRF": b.csrf}, body).code(), "account_page_expired")
	expect(t, "the page itself", b.post("/api/account/password", body).status, 201)

	for _, path := range []string{"/", "/account/", "/account/authorize/", "/privacy/", "/assets/site.js", "/assets/site.css"} {
		response, err := http.Get(w.origin + path)
		if err != nil || response.StatusCode != 200 || !strings.Contains(response.Header.Get("Content-Security-Policy"), "frame-ancestors 'none'") {
			t.Errorf("%s: %v %v", path, response, err)
		}
		response.Body.Close()
	}
	expect(t, "a route this server does not have", w.app("GET", "/api/ai/session", "", nil).code(), "not_found")
}

func TestACodeIsSpentOnce(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	tokens := b.signIn()
	expect(t, "tokens", tokens.text("tokenType"), "Bearer")
	me := w.app("GET", "/api/account/me", tokens.text("accessToken"), nil)
	account, _ := me.body["account"].(map[string]any)
	membership, _ := account["membership"].(map[string]any)
	expect(t, "whose", account["email"], "one@example.test")
	expect(t, "every account may use everything", len(membership["entitlements"].([]any)), 2)
	expect(t, "without a token", w.app("GET", "/api/account/me", "", nil).code(), "account_token_invalid")

	asked := map[string]any{"clientId": clientID, "redirectUri": redirectURI, "codeChallenge": strings.Repeat("a", 43), "codeChallengeMethod": "S256", "state": "s"}
	callback, _ := url.Parse(b.post("/api/account/authorize", asked).text("callback"))
	trade := map[string]any{"grantType": "authorization_code", "code": callback.Query().Get("code"), "codeVerifier": strings.Repeat("b", 43), "clientId": clientID, "redirectUri": redirectURI}
	expect(t, "another verifier", w.app("POST", "/api/account/token", "", trade).code(), "account_grant_invalid")
	expect(t, "an application nobody knows", b.post("/api/account/authorize", map[string]any{"clientId": "other", "redirectUri": "https://elsewhere.example/", "codeChallenge": strings.Repeat("a", 43), "codeChallengeMethod": "S256", "state": "s"}).code(), "account_client_unknown")
	signedOut := w.browser()
	expect(t, "nobody signed in", signedOut.post("/api/account/authorize", asked).code(), "account_sign_in_required")
}

// The answer to a refresh may be lost. The token that was used stays good until
// one of the pairs given for it is used; from then on it is used up.
func TestALostAnswer(t *testing.T) {
	w := start(t, "open")
	first := w.account("one@example.test").signIn()
	one := w.refresh(first.text("refreshToken"))
	two := w.refresh(first.text("refreshToken"))
	expect(t, "asked again", two.status, 201)
	me := func(a answer) string { return w.app("GET", "/api/account/me", a.text("accessToken"), nil).code() }
	expect(t, "the token before the refresh", me(first), "account_token_invalid")
	expect(t, "the first answer's", me(one), "account_token_invalid")
	expect(t, "the last answer's", me(two), "")

	// The app went on with the second answer.
	expect(t, "a late request of its own", w.refresh(first.text("refreshToken")).code(), "account_rate_limited")
	expect(t, "nothing ended", me(two), "")
	three := w.refresh(two.text("refreshToken"))
	expect(t, "on with it", me(three), "")

	// Long after, the same token again: somebody copied it, and nobody goes on.
	w.later(3 * time.Minute)
	expect(t, "a copy", w.refresh(one.text("refreshToken")).code(), "account_grant_invalid")
	expect(t, "over", me(three), "account_token_invalid")
	expect(t, "for everybody", w.refresh(three.text("refreshToken")).code(), "account_grant_invalid")
}

func TestTokensRunOut(t *testing.T) {
	w := start(t, "open")
	tokens := w.account("one@example.test").signIn()
	w.later(61 * time.Minute)
	expect(t, "after an hour", w.app("GET", "/api/account/me", tokens.text("accessToken"), nil).code(), "account_token_invalid")
	renewed := w.refresh(tokens.text("refreshToken"))
	expect(t, "renewed", renewed.status, 201)
	w.later(91 * 24 * time.Hour)
	if err := w.site.Tidy(); err != nil {
		t.Fatal(err)
	}
	expect(t, "after ninety days", w.refresh(renewed.text("refreshToken")).code(), "account_grant_invalid")
	list, _ := w.site.Accounts()
	expect(t, "the account stays", len(list), 1)
}

func TestARemovedDeviceIsToldWhy(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	one, two := b.signIn(), b.signIn()
	_, key, _ := ed25519.GenerateKey(rand.Reader)
	expect(t, "registered", w.app("POST", "/api/account/device", two.text("accessToken"), map[string]any{"signedRecord": w.record(key, 1)}).status, 201)
	list := w.app("GET", "/api/account/devices", one.text("accessToken"), nil)
	devices := list.body["devices"].([]any)
	expect(t, "one device", len(devices), 1)
	id := devices[0].(map[string]any)["deviceId"]
	expect(t, "removed", w.app("POST", "/api/account/devices/remove", one.text("accessToken"), map[string]any{"deviceId": id}).body["removed"], true)
	refused := w.refresh(two.text("refreshToken"))
	expect(t, "its sign-in is over", refused.code(), "account_grant_invalid")
	expect(t, "and it is told why", refused.body["error"].(map[string]any)["reason"], "device_removed")
	expect(t, "the same key", w.app("POST", "/api/account/device", one.text("accessToken"), map[string]any{"signedRecord": w.record(key, 2)}).code(), "account_device_removed")
	expect(t, "a signed-out one is not told so", w.refresh("xsrt_nothing").body["error"].(map[string]any)["reason"], nil)
}

func TestWhatSurvivesARestart(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	one, two := b.signIn(), b.signIn()
	_, a, _ := ed25519.GenerateKey(rand.Reader)
	_, c, _ := ed25519.GenerateKey(rand.Reader)
	w.app("POST", "/api/account/device", one.text("accessToken"), map[string]any{"signedRecord": w.record(a, 1)})
	w.app("POST", "/api/account/device", two.text("accessToken"), map[string]any{"signedRecord": w.record(c, 1)})
	to := identity.DeviceID(c.Public().(ed25519.PublicKey))
	sent := w.app("POST", "/api/relay/send", one.text("accessToken"), map[string]any{"to": to, "id": random(16), "ciphertext": "AQID"})
	expect(t, "stored", sent.body["stored"], true)
	written := w.app("POST", "/api/storage/write", one.text("accessToken"), map[string]any{"epoch": 1, "writes": []any{
		map[string]any{"collection": "settings", "id": "all", "base": 0, "ciphertext": "BAUG"}}})
	expect(t, "written", written.body["results"].([]any)[0].(map[string]any)["version"], float64(1))

	w.open("open")
	inbox := w.app("GET", "/api/relay/inbox", two.text("accessToken"), nil)
	envelopes := inbox.body["envelopes"].([]any)
	expect(t, "the envelope waits", len(envelopes), 1)
	expect(t, "as it was sent", envelopes[0].(map[string]any)["ciphertext"], "AQID")
	changes := w.app("GET", "/api/storage/changes", two.text("accessToken"), nil)
	expect(t, "the object is there", changes.body["changes"].([]any)[0].(map[string]any)["ciphertext"], "BAUG")

	// A week later nobody is handed the envelope any more.
	w.later(8 * 24 * time.Hour)
	fresh := w.refresh(two.text("refreshToken"))
	expect(t, "gone", len(w.app("GET", "/api/relay/inbox", fresh.text("accessToken"), nil).body["envelopes"].([]any)), 0)
}

// Whoever was away while a deletion mark was cleared has to read everything again.
func TestADeletionMarkThatIsGone(t *testing.T) {
	w := start(t, "open")
	tokens := w.account("one@example.test").signIn()
	write := func(entry map[string]any) answer {
		entry["collection"], entry["id"] = "phrases", "p1"
		return w.app("POST", "/api/storage/write", tokens.text("accessToken"), map[string]any{"epoch": 1, "writes": []any{entry}})
	}
	write(map[string]any{"base": 0, "ciphertext": "AQ"})
	conflict := write(map[string]any{"base": 0, "ciphertext": "Ag"}).body["results"].([]any)[0].(map[string]any)
	expect(t, "made from an old version", conflict["error"], "storage_conflict")
	expect(t, "with what is there", conflict["current"].(map[string]any)["ciphertext"], "AQ")
	write(map[string]any{"base": 1, "deleted": true})
	changes := func(after string) answer {
		return w.app("GET", "/api/storage/changes?after="+after, tokens.text("accessToken"), nil)
	}
	mark := changes("1").body["changes"].([]any)[0].(map[string]any)
	expect(t, "a mark", mark["deleted"], true)
	expect(t, "without bytes", mark["ciphertext"], nil)

	// The sign-in is kept alive meanwhile: it would run out in the same ninety days.
	w.later(89 * 24 * time.Hour)
	tokens = w.refresh(tokens.text("refreshToken"))
	w.later(2 * 24 * time.Hour)
	if err := w.site.Tidy(); err != nil {
		t.Fatal(err)
	}
	tokens = w.refresh(tokens.text("refreshToken"))
	expect(t, "from before the mark", changes("1").code(), "storage_cursor_expired")
	expect(t, "from the start", len(changes("0").body["changes"].([]any)), 0)
	expect(t, "from where the account stands", changes("2").status, 200)
}

func TestTheOwnersCommands(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	tokens := b.signIn()
	fresh, err := w.site.ResetPassword("One@example.test")
	if err != nil || len(fresh) < 12 {
		t.Fatalf("reset: %q %v", fresh, err)
	}
	if _, err := w.site.ResetPassword("nobody@example.test"); err == nil {
		t.Error("an account that is not there")
	}
	expect(t, "its apps are signed out", w.refresh(tokens.text("refreshToken")).code(), "account_grant_invalid")
	b = w.browser()
	expect(t, "the old password", b.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password}).code(), "account_wrong_credentials")
	expect(t, "the new one", b.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": fresh}).status, 201)

	copyTo := filepath.Join(t.TempDir(), "copy.db")
	if err := w.site.Backup(copyTo); err != nil {
		t.Fatal(err)
	}
	db, err := Open(context.Background(), copyTo)
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	list, _ := New(config.Config{Origin: w.origin}, db).Accounts()
	expect(t, "the copy has the account", len(list), 1)

	// Deleting asks for the password again, from an app as from the page.
	tokens = b.signIn()
	expect(t, "a wrong password", w.app("POST", "/api/account/delete", tokens.text("accessToken"), map[string]any{"password": "not this one"}).code(), "account_wrong_password")
	expect(t, "still there", w.app("GET", "/api/account/me", tokens.text("accessToken"), nil).status, 200)
	expect(t, "deleted", w.app("POST", "/api/account/delete", tokens.text("accessToken"), map[string]any{"password": fresh}).body["deleted"], true)
	expect(t, "its tokens are dead", w.app("GET", "/api/account/me", tokens.text("accessToken"), nil).code(), "account_token_invalid")
	list, _ = w.site.Accounts()
	expect(t, "nobody left", len(list), 0)
}
