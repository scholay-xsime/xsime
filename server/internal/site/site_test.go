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
	"os"
	"path/filepath"
	"strconv"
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
	// Behind a proxy whose X-Forwarded-For is believed.
	proxied bool
}

// The arithmetic of a password is meant to be slow. The tests make hundreds of
// keys and say nothing about how long one takes, so here it is quick.
func TestMain(m *testing.M) {
	rounds = 1000
	os.Exit(m.Run())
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
	w.site = New(config.Config{Origin: w.origin, DataDir: w.dir, Registration: registration, TrustProxy: w.proxied}, db)
	w.server.Config.Handler = w.site.Handler()
}

// count answers a question about the data that has a number for an answer.
func (w *world) count(query string, values ...any) (n int) {
	w.site.mu.Lock()
	defer w.site.mu.Unlock()
	w.site.one(query, values, &n)
	return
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
	code, made, err := w.site.RegistrationCode()
	if err != nil || len(code) != 14 || !made {
		t.Fatalf("code %q, made %v: %v", code, made, err)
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
	again, made, _ := w.site.RegistrationCode()
	expect(t, "the code is kept", again, code)
	expect(t, "and is not made again", made, false)
	expect(t, "closed", w.browser().post("/api/account/register", map[string]any{"email": "three@example.test", "password": password, "code": code}).code(), "account_registration_closed")

	// A code that went further than it should is replaced; the one before makes no more accounts.
	w.open("code")
	fresh, err := w.site.NewRegistrationCode()
	if err != nil || len(fresh) != 14 || fresh == code {
		t.Fatalf("a new code %q: %v", fresh, err)
	}
	b = w.browser()
	expect(t, "the old code", b.post("/api/account/register", map[string]any{"email": "four@example.test", "password": password, "code": code}).code(), "account_registration_code")
	expect(t, "the new code", b.post("/api/account/register", map[string]any{"email": "four@example.test", "password": password, "code": fresh}).status, 201)
	expect(t, "who was there stays", b.w.count("SELECT COUNT(*) FROM accounts"), 2)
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
	expect(t, "nothing is kept of its tokens", w.count("SELECT COUNT(*) FROM refresh")+w.count("SELECT COUNT(*) FROM signins"), 0)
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
	// A copy is never written over another: the second of a day would destroy the first.
	if err := w.site.Backup(copyTo); err == nil || !strings.Contains(err.Error(), "there already") {
		t.Errorf("a second copy to the same file: %v", err)
	}
	if err := w.site.Backup(filepath.Join(filepath.Dir(copyTo), "copy-2.db")); err != nil {
		t.Errorf("a second copy under another name: %v", err)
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

// device signs an app in on the page and registers a device for it. It returns the tokens and the device's id.
func (b *browser) device() (answer, string) {
	b.w.t.Helper()
	tokens := b.signIn()
	_, key, _ := ed25519.GenerateKey(rand.Reader)
	if a := b.w.app("POST", "/api/account/device", tokens.text("accessToken"), map[string]any{"signedRecord": b.w.record(key, 1)}); a.status != 201 {
		b.w.t.Fatalf("device: %v", a)
	}
	return tokens, identity.DeviceID(key.Public().(ed25519.PublicKey))
}

// Two accounts on one server are two households: neither reaches anything of the other's.
func TestOneAccountDoesNotReachAnother(t *testing.T) {
	w := start(t, "open")
	a, b := w.account("one@example.test"), w.account("two@example.test")
	a1, _ := a.device()
	a2, a2ID := a.device()
	b1, b1ID := b.device()
	token := func(of answer) string { return of.text("accessToken") }

	// Devices.
	theirs := w.app("GET", "/api/account/devices", token(b1), nil).body["devices"].([]any)
	expect(t, "the other sees its own device only", len(theirs), 1)
	expect(t, "which is its own", theirs[0].(map[string]any)["deviceId"], b1ID)
	// The answer is the contract's: nothing was removed, for the account has no such device.
	expect(t, "removing a device of the first", w.app("POST", "/api/account/devices/remove", token(b1), map[string]any{"deviceId": a2ID}).body["removed"], false)
	expect(t, "which is still there", len(w.app("GET", "/api/account/devices", token(a1), nil).body["devices"].([]any)), 2)
	expect(t, "and still signed in", w.app("GET", "/api/account/me", token(a2), nil).status, 200)

	// Envelopes.
	expect(t, "sending to a device of the first", w.app("POST", "/api/relay/send", token(b1), map[string]any{"to": a2ID, "id": random(16), "ciphertext": "AQID"}).code(), "relay_recipient_unknown")
	expect(t, "the first to its own", w.app("POST", "/api/relay/send", token(a1), map[string]any{"to": a2ID, "id": random(16), "ciphertext": "AQID"}).body["stored"], true)
	expect(t, "the first to the other's", w.app("POST", "/api/relay/send", token(a1), map[string]any{"to": b1ID, "id": random(16), "ciphertext": "AQID"}).code(), "relay_recipient_unknown")
	waiting := w.app("GET", "/api/relay/inbox", token(a2), nil).body["envelopes"].([]any)
	expect(t, "one waits", len(waiting), 1)
	receipt := waiting[0].(map[string]any)["receipt"]
	expect(t, "nothing waits for the other", len(w.app("GET", "/api/relay/inbox", token(b1), nil).body["envelopes"].([]any)), 0)
	for who, tokens := range map[string]answer{"the other account": b1, "the device that sent it": a1} {
		expect(t, who+" acknowledges it", w.app("POST", "/api/relay/ack", token(tokens), map[string]any{"receipts": []any{receipt}}).body["deleted"], float64(0))
	}
	expect(t, "it still waits", len(w.app("GET", "/api/relay/inbox", token(a2), nil).body["envelopes"].([]any)), 1)
	expect(t, "for the one it is for", w.app("POST", "/api/relay/ack", token(a2), map[string]any{"receipts": []any{receipt}}).body["deleted"], float64(1))

	// Objects.
	write := func(tokens answer, entry map[string]any) map[string]any {
		entry["collection"], entry["id"] = "phrases", "p1"
		return w.app("POST", "/api/storage/write", token(tokens), map[string]any{"epoch": 1, "writes": []any{entry}}).body["results"].([]any)[0].(map[string]any)
	}
	expect(t, "the first writes", write(a1, map[string]any{"base": 0, "ciphertext": "AQ"})["version"], float64(1))
	expect(t, "the other sees nothing", len(w.app("GET", "/api/storage/changes", token(b1), nil).body["changes"].([]any)), 0)
	expect(t, "cannot delete it", write(b1, map[string]any{"base": 1, "deleted": true})["error"], "storage_conflict")
	expect(t, "and writes its own under the same name", write(b1, map[string]any{"base": 0, "ciphertext": "Ag"})["version"], float64(1))
	mine := w.app("GET", "/api/storage/changes", token(a2), nil).body["changes"].([]any)
	expect(t, "the first's is as it was", mine[0].(map[string]any)["ciphertext"], "AQ")
	expect(t, "emptying the other's", w.app("POST", "/api/storage/reset", token(b1), map[string]any{"epoch": 1}).status, 201)
	expect(t, "leaves the first's", len(w.app("GET", "/api/storage/changes", token(a2), nil).body["changes"].([]any)), 1)

	// Deleting one account leaves the other whole.
	expect(t, "the other goes", w.app("POST", "/api/account/delete", token(b1), map[string]any{"password": password}).body["deleted"], true)
	expect(t, "the first's devices", len(w.app("GET", "/api/account/devices", token(a1), nil).body["devices"].([]any)), 2)
	expect(t, "and object", w.count("SELECT COUNT(*) FROM objects"), 1)
}

// from is a browser that reaches the server through its proxy from that address.
func (w *world) from(address string) *browser {
	jar, _ := cookiejar.New(nil)
	b := &browser{w: w, client: &http.Client{Jar: jar, Transport: forwarded(address)}}
	b.csrf = b.get("/api/account/session").text("csrf")
	return b
}

type forwarded string

func (f forwarded) RoundTrip(r *http.Request) (*http.Response, error) {
	r = r.Clone(r.Context())
	// What the caller claims comes first; the proxy appends what it saw.
	r.Header.Set("X-Forwarded-For", "192.0.2.99, "+string(f))
	return http.DefaultTransport.RoundTrip(r)
}

// Strangers who know an address cannot keep its owner out, and cannot guess for long either.
func TestGuessingAPassword(t *testing.T) {
	w := &world{t: t, dir: t.TempDir(), proxied: true}
	w.server = httptest.NewUnstartedServer(nil)
	w.origin = "http://" + w.server.Listener.Addr().String()
	w.open("open")
	w.server.Start()
	t.Cleanup(w.server.Close)
	w.from("198.51.100.1").post("/api/account/register", map[string]any{"email": "one@example.test", "password": password})

	guess := func(b *browser, with string) string {
		return b.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": with}).code()
	}
	stranger := w.from("203.0.113.5")
	for n := 1; n <= 10; n++ {
		expect(t, "guess "+strconv.Itoa(n), guess(stranger, "guess "+strconv.Itoa(n)), "account_wrong_credentials")
	}
	expect(t, "the eleventh from there", guess(stranger, "guess 11"), "account_rate_limited")
	expect(t, "even the right one, from there", guess(stranger, password), "account_rate_limited")
	expect(t, "the owner, from home", guess(w.from("198.51.100.1"), password), "")

	// One line at home has a whole /64 of IPv6 addresses: all of them count as one place.
	for n := 1; n <= 10; n++ {
		expect(t, "from address "+strconv.Itoa(n), guess(w.from("2001:db8:7:7::"+strconv.Itoa(n)), "guess"), "account_wrong_credentials")
	}
	expect(t, "an eleventh address of that line", guess(w.from("2001:db8:7:7:ffff::1"), "guess"), "account_rate_limited")
	expect(t, "the line next door", guess(w.from("2001:db8:7:8::1"), "guess"), "account_wrong_credentials")

	// From many places: a hundred at one address in a quarter of an hour, then nobody.
	w.site.limits.Reset()
	for n := 0; n < 100; n++ {
		if code := guess(w.from("203.0.113."+strconv.Itoa(n)), "guess"); code != "account_wrong_credentials" {
			t.Fatalf("place %d: %s", n, code)
		}
	}
	expect(t, "the hundred and first place", guess(w.from("198.51.100.200"), "guess"), "account_rate_limited")
	w.later(16 * time.Minute)
	w.site.limits.Reset() // the limiter keeps real time; the quarter of an hour is over
	expect(t, "later", guess(w.from("198.51.100.1"), password), "")
}

// Where a caller comes from, as the limits count it.
func TestWhereACallerComesFrom(t *testing.T) {
	plain, proxied := New(config.Config{Origin: "http://localhost"}, nil), New(config.Config{Origin: "http://localhost", TrustProxy: true}, nil)
	ask := func(s *Site, remote string, forwarded ...string) string {
		r := httptest.NewRequest("GET", "/", nil)
		r.RemoteAddr = remote
		for _, one := range forwarded {
			r.Header.Add("X-Forwarded-For", one)
		}
		return s.address(r)
	}
	expect(t, "directly", ask(plain, "198.51.100.7:4000"), "198.51.100.7")
	expect(t, "a header nobody asked for", ask(plain, "198.51.100.7:4000", "203.0.113.9"), "198.51.100.7")
	expect(t, "behind the proxy", ask(proxied, "127.0.0.1:4000", "203.0.113.9"), "203.0.113.9")
	expect(t, "what the caller claimed comes first", ask(proxied, "127.0.0.1:4000", "10.9.9.9, 203.0.113.9"), "203.0.113.9")
	expect(t, "in two headers", ask(proxied, "127.0.0.1:4000", "10.9.9.9", "203.0.113.9"), "203.0.113.9")
	expect(t, "not an address", ask(proxied, "127.0.0.1:4000", "10.9.9.9, somebody"), "127.0.0.1")
	expect(t, "an empty header", ask(proxied, "127.0.0.1:4000", ""), "127.0.0.1")
	expect(t, "no header", ask(proxied, "127.0.0.1:4000"), "127.0.0.1")
	expect(t, "IPv6 is its network", ask(plain, "[2001:db8:1:2:aaaa:bbbb:cccc:dddd]:4000"), "2001:db8:1:2::/64")
	expect(t, "through the proxy too", ask(proxied, "127.0.0.1:4000", "2001:db8:1:2::9"), "2001:db8:1:2::/64")
	expect(t, "with a zone", ask(plain, "[fe80::1%eth0]:4000"), "fe80::/64")
	expect(t, "IPv4 written as IPv6", ask(plain, "[::ffff:198.51.100.7]:4000"), "198.51.100.7")
}

// What strangers can make the server do without an account is bounded.
func TestWhatStrangersCost(t *testing.T) {
	w := start(t, "open")
	b := w.account("one@example.test")
	tokens := b.signIn()

	// Looking at a page leaves nothing behind.
	for n := 0; n < 300; n++ {
		w.browser()
	}
	expect(t, "visits kept: the one that is signed in", w.count("SELECT COUNT(*) FROM visits"), 1)
	// A cookie somebody made up is a visit like any other, signed in to nothing.
	made := w.browser()
	expect(t, "nobody", made.get("/api/account/session").body["signedIn"], false)
	expect(t, "signing out", b.post("/api/account/sign-out", nil).status, 201)
	expect(t, "leaves no visit", w.count("SELECT COUNT(*) FROM visits"), 0)
	expect(t, "and the page can go on", b.post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password}).status, 201)

	// An account keeps its twenty most recent browsers.
	for n := 0; n < 25; n++ {
		w.site.limits.Reset()
		w.browser().post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password})
	}
	expect(t, "browsers kept", w.count("SELECT COUNT(*) FROM visits"), 20)
	expect(t, "the latest among them", b.get("/api/account/session").body["signedIn"], false)

	// While both places for a password's arithmetic are taken, a third asker is
	// told to come back, and every device goes on being answered meanwhile.
	w.site.limits.Reset()
	w.site.patience = 50 * time.Millisecond
	w.site.hashers <- struct{}{}
	w.site.hashers <- struct{}{}
	began := time.Now()
	expect(t, "a third password", w.browser().post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password}).code(), "account_rate_limited")
	expect(t, "a device meanwhile", w.app("GET", "/api/account/me", tokens.text("accessToken"), nil).status, 200)
	if took := time.Since(began); took > 5*time.Second {
		t.Errorf("waited %v", took)
	}
	<-w.site.hashers
	<-w.site.hashers
	expect(t, "afterwards", w.browser().post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": password}).status, 201)

	// A password of megabytes is not hashed whole, and is wrong.
	expect(t, "a very long password", w.browser().post("/api/account/sign-in", map[string]any{"email": "one@example.test", "password": strings.Repeat("x", 1<<20)}).code(), "account_wrong_credentials")
}

// Deleting never fails for want of room, and cannot be used to fill the server either.
func TestDeletionMarksAreBounded(t *testing.T) {
	w := start(t, "open")
	tokens := w.account("one@example.test").signIn()
	maxMarks = 3
	t.Cleanup(func() { maxMarks = maxObjects })
	write := func(entries ...any) []any {
		return w.app("POST", "/api/storage/write", tokens.text("accessToken"), map[string]any{"epoch": 1, "writes": entries}).body["results"].([]any)
	}
	entry := func(id string, base int, deleted bool) map[string]any {
		e := map[string]any{"collection": "phrases", "id": id, "base": base}
		if deleted {
			e["deleted"] = true
		} else {
			e["ciphertext"] = "AQ"
		}
		return e
	}
	expect(t, "deleting what was never there", write(entry("never", 0, true))[0].(map[string]any)["error"], "storage_invalid")
	expect(t, "leaves no mark", w.count("SELECT COUNT(*) FROM objects"), 0)
	for n := 1; n <= 5; n++ {
		id := "p" + strconv.Itoa(n)
		results := write(entry(id, 0, false), entry(id, 1, true))
		expect(t, id+" deleted", results[1].(map[string]any)["version"], float64(2))
	}
	expect(t, "marks kept", w.count("SELECT COUNT(*) FROM objects WHERE deleted = 1"), 3)
	// Changes 1 to 10 were made; the marks of p1 and p2 (changes 2 and 4) went early.
	changes := func(after string) answer {
		return w.app("GET", "/api/storage/changes?after="+after, tokens.text("accessToken"), nil)
	}
	expect(t, "whoever stands before a mark that went reads again", changes("3").code(), "storage_cursor_expired")
	expect(t, "whoever stands after them goes on", changes("4").status, 200)
	expect(t, "from the start", len(changes("0").body["changes"].([]any)), 3)
	// A mark may be written over, and deleted again, as often as its owner likes: it stays one row.
	expect(t, "over a mark", write(entry("p5", 2, false))[0].(map[string]any)["version"], float64(3))
}
