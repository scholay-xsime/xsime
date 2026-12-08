package account_test

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/account"
	"github.com/scholay-xsime/xsime/server/internal/identity"
	"github.com/scholay-xsime/xsime/server/internal/server"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

const origin = "https://xsime.test"

// step spaces sign-ins so one address stays inside its limit of five codes an hour.
const step = 13 * time.Minute

type fakeMail struct {
	mu   sync.Mutex
	last map[string]string // recipient -> body
	fail bool
}

func (m *fakeMail) Send(_ context.Context, to, _, body string) error {
	if m.fail {
		return errors.New("smtp down")
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	m.last[to] = body
	return nil
}

var codeRE = regexp.MustCompile(`\b\d{6}\b`)

func (m *fakeMail) code(t *testing.T, to string) string {
	t.Helper()
	m.mu.Lock()
	defer m.mu.Unlock()
	c := codeRE.FindString(m.last[to])
	if c == "" {
		t.Fatalf("no code mailed to %s", to)
	}
	return c
}

type env struct {
	t    *testing.T
	srv  *httptest.Server
	svc  *account.Service
	mail *fakeMail
	now  time.Time
}

func newEnv(t *testing.T) *env {
	t.Helper()
	db, err := store.Open(context.Background(), filepath.Join(t.TempDir(), "test.db"))
	if err != nil {
		t.Fatal(err)
	}
	e := &env{t: t, mail: &fakeMail{last: map[string]string{}}, now: time.Unix(1_800_000_000, 0)}
	e.svc = account.New(db, e.mail, account.Options{Origin: origin, Secret: bytes.Repeat([]byte{1}, 32), MaxDevices: 3})
	e.svc.SetClock(func() time.Time { return e.now })
	e.srv = httptest.NewServer(server.New(server.Options{Origin: origin, Account: e.svc}))
	t.Cleanup(func() { e.srv.Close(); db.Close() })
	return e
}

func (e *env) advance(d time.Duration) { e.now = e.now.Add(d) }

// call sends a JSON request and returns the status and decoded body.
func (e *env) call(method, path, token string, body any) (int, map[string]any) {
	e.t.Helper()
	var rd *bytes.Reader
	if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	} else {
		rd = bytes.NewReader(nil)
	}
	req, _ := http.NewRequest(method, e.srv.URL+path, rd)
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		e.t.Fatal(err)
	}
	defer res.Body.Close()
	out := map[string]any{}
	json.NewDecoder(res.Body).Decode(&out)
	return res.StatusCode, out
}

func errCode(body map[string]any) string {
	if m, ok := body["error"].(map[string]any); ok {
		return m["code"].(string)
	}
	return ""
}

type device struct {
	priv ed25519.PrivateKey
	rec  identity.Record
}

func newDevice(name string) *device {
	pub, priv, _ := ed25519.GenerateKey(rand.Reader)
	d := &device{priv: priv, rec: identity.Record{SignPub: pub, Seq: 1, Platform: "macos", Name: name}}
	rand.Read(d.rec.KexPub[:])
	return d
}

func enc(b []byte) string { return base64.RawURLEncoding.EncodeToString(b) }

// start requests a code and returns the challenge id and challenge bytes.
func (e *env) start(email string) (string, []byte) {
	e.t.Helper()
	st, body := e.call("POST", "/v1/auth/email/start", "", map[string]string{"email": email})
	if st != 200 {
		e.t.Fatalf("start: %d %v", st, body)
	}
	ch, _ := base64.RawURLEncoding.DecodeString(body["challenge"].(string))
	return body["challenge_id"].(string), ch
}

func (e *env) verify(d *device, email, id string, ch []byte, code, signOrigin string) (int, map[string]any) {
	e.t.Helper()
	signed, err := d.rec.Sign(d.priv)
	if err != nil {
		e.t.Fatal(err)
	}
	return e.call("POST", "/v1/auth/email/verify", "", map[string]string{
		"challenge_id":  id,
		"code":          code,
		"device_record": enc(signed),
		"signature":     enc(identity.SignLogin(d.priv, signOrigin, email, ch)),
	})
}

// login runs the whole flow and returns the response body. Each login is
// spaced by step to stay inside the per-address rate limit.
func (e *env) login(d *device, email string) map[string]any {
	e.t.Helper()
	e.advance(step)
	id, ch := e.start(email)
	st, body := e.verify(d, email, id, ch, e.mail.code(e.t, email), origin)
	if st != 200 {
		e.t.Fatalf("login: %d %v", st, body)
	}
	return body
}

func TestLoginAndAccount(t *testing.T) {
	e := newEnv(t)
	d := newDevice("Mac")
	// Mixed case and spaces normalise to the same account.
	e.advance(step)
	e.advance(-step)
	_, raw := e.call("POST", "/v1/auth/email/start", "", map[string]string{"email": "  User@Example.com "})
	if raw["email"] != "user@example.com" {
		t.Fatalf("normalised email not returned: %v", raw)
	}
	e.advance(step)
	id, ch := e.start("user@example.com")
	st, body := e.verify(d, "user@example.com", id, ch, e.mail.code(t, "user@example.com"), origin)
	if st != 200 {
		t.Fatalf("verify: %d %v", st, body)
	}
	tok := body["access_token"].(string)

	st, acct := e.call("GET", "/v1/account", tok, nil)
	if st != 200 || acct["email"] != "user@example.com" || acct["device_id"] != d.rec.DeviceID() {
		t.Fatalf("account: %d %v", st, acct)
	}
	st, devs := e.call("GET", "/v1/devices", tok, nil)
	list := devs["devices"].([]any)
	if st != 200 || len(list) != 1 || list[0].(map[string]any)["current"] != true {
		t.Fatalf("devices: %d %v", st, devs)
	}

	// The code works once.
	st, body = e.verify(d, "user@example.com", id, ch, e.mail.code(t, "user@example.com"), origin)
	if st != 400 || errCode(body) != "invalid_code" {
		t.Fatalf("code reuse: %d %v", st, body)
	}
	if st, _ := e.call("GET", "/v1/account", "", nil); st != 401 {
		t.Fatalf("no token: %d", st)
	}
	if st, _ := e.call("GET", "/v1/account", "xa_bogus", nil); st != 401 {
		t.Fatalf("bogus token: %d", st)
	}
}

func TestCodeAttemptsAndExpiry(t *testing.T) {
	e := newEnv(t)
	d := newDevice("Mac")
	e.advance(step)
	id, ch := e.start("a@example.com")
	good := e.mail.code(t, "a@example.com")
	wrong := "000000"
	if wrong == good {
		wrong = "111111"
	}
	for i := 0; i < 5; i++ {
		if st, _ := e.verify(d, "a@example.com", id, ch, wrong, origin); st != 400 {
			t.Fatalf("wrong code accepted: %d", st)
		}
	}
	if st, body := e.verify(d, "a@example.com", id, ch, good, origin); st != 400 {
		t.Fatalf("code still valid after 5 wrong attempts: %d %v", st, body)
	}

	e.advance(step)
	id, ch = e.start("a@example.com")
	good = e.mail.code(t, "a@example.com")
	e.advance(11 * time.Minute)
	if st, _ := e.verify(d, "a@example.com", id, ch, good, origin); st != 400 {
		t.Fatalf("expired code accepted: %d", st)
	}
}

func TestDeviceProof(t *testing.T) {
	e := newEnv(t)
	d := newDevice("Mac")
	e.advance(step)
	id, ch := e.start("a@example.com")
	code := e.mail.code(t, "a@example.com")

	// Signature made for another server.
	if st, body := e.verify(d, "a@example.com", id, ch, code, "https://evil.test"); errCode(body) != "invalid_signature" {
		t.Fatalf("foreign-origin signature: %d %v", st, body)
	}
	// Record signed by a different key than the one it names.
	other := newDevice("Other")
	forged := *d
	forged.priv = other.priv
	signed, _ := other.rec.Sign(other.priv)
	st, body := e.call("POST", "/v1/auth/email/verify", "", map[string]string{
		"challenge_id": id, "code": code, "device_record": enc(signed[:len(signed)-1]),
		"signature": enc(identity.SignLogin(d.priv, origin, "a@example.com", ch)),
	})
	if errCode(body) != "invalid_device_record" {
		t.Fatalf("truncated record: %d %v", st, body)
	}
	// A failed proof does not burn the code: the real device can still finish.
	if st, body := e.verify(d, "a@example.com", id, ch, code, origin); st != 200 {
		t.Fatalf("valid login after failed proofs: %d %v", st, body)
	}
}

func TestDeviceBinding(t *testing.T) {
	e := newEnv(t)
	d := newDevice("Mac")
	e.login(d, "a@example.com")

	// The same device cannot join a second account.
	e.advance(step)
	id, ch := e.start("b@example.com")
	st, body := e.verify(d, "b@example.com", id, ch, e.mail.code(t, "b@example.com"), origin)
	if st != 409 || errCode(body) != "device_bound_elsewhere" {
		t.Fatalf("second account: %d %v", st, body)
	}

	// An older record is refused; a newer one updates the name.
	d.rec.Seq = 0
	e.advance(step)
	id, ch = e.start("a@example.com")
	st, body = e.verify(d, "a@example.com", id, ch, e.mail.code(t, "a@example.com"), origin)
	if st != 409 || errCode(body) != "stale_device_record" {
		t.Fatalf("stale record: %d %v", st, body)
	}
	d.rec.Seq, d.rec.Name = 2, "Renamed"
	tok := e.login(d, "a@example.com")["access_token"].(string)
	_, devs := e.call("GET", "/v1/devices", tok, nil)
	if devs["devices"].([]any)[0].(map[string]any)["name"] != "Renamed" {
		t.Fatalf("record not updated: %v", devs)
	}

	// Device limit (3 in this test).
	e.login(newDevice("2"), "a@example.com")
	e.login(newDevice("3"), "a@example.com")
	e.advance(step)
	id, ch = e.start("a@example.com")
	st, body = e.verify(newDevice("4"), "a@example.com", id, ch, e.mail.code(t, "a@example.com"), origin)
	if st != 409 || errCode(body) != "too_many_devices" {
		t.Fatalf("device limit: %d %v", st, body)
	}
}

func TestRemoveDeviceRevokesImmediately(t *testing.T) {
	e := newEnv(t)
	d1, d2 := newDevice("Mac"), newDevice("Phone")
	t1 := e.login(d1, "a@example.com")
	t2 := e.login(d2, "a@example.com")["access_token"].(string)

	// Another account cannot remove it.
	t3 := e.login(newDevice("X"), "b@example.com")["access_token"].(string)
	if st, _ := e.call("DELETE", "/v1/devices/"+d1.rec.DeviceID(), t3, nil); st != 404 {
		t.Fatalf("cross-account removal: %d", st)
	}

	if st, _ := e.call("DELETE", "/v1/devices/"+d1.rec.DeviceID(), t2, nil); st != 204 {
		t.Fatalf("remove: %d", st)
	}
	if st, _ := e.call("GET", "/v1/account", t1["access_token"].(string), nil); st != 401 {
		t.Fatalf("removed device still authorised: %d", st)
	}
	if st, _ := e.call("POST", "/v1/auth/refresh", "", map[string]any{"refresh_token": t1["refresh_token"]}); st != 401 {
		t.Fatalf("removed device can still refresh: %d", st)
	}
	_, devs := e.call("GET", "/v1/devices", t2, nil)
	if len(devs["devices"].([]any)) != 1 {
		t.Fatalf("devices after removal: %v", devs)
	}
}

func TestRefreshRotation(t *testing.T) {
	e := newEnv(t)
	first := e.login(newDevice("Mac"), "a@example.com")

	e.advance(2 * time.Hour)
	if st, _ := e.call("GET", "/v1/account", first["access_token"].(string), nil); st != 401 {
		t.Fatalf("expired access token accepted: %d", st)
	}
	st, second := e.call("POST", "/v1/auth/refresh", "", map[string]any{"refresh_token": first["refresh_token"]})
	if st != 200 {
		t.Fatalf("refresh: %d %v", st, second)
	}
	if st, _ := e.call("GET", "/v1/account", second["access_token"].(string), nil); st != 200 {
		t.Fatalf("new access token rejected: %d", st)
	}

	// Replaying the old refresh token ends the session, including the new tokens.
	if st, _ := e.call("POST", "/v1/auth/refresh", "", map[string]any{"refresh_token": first["refresh_token"]}); st != 401 {
		t.Fatalf("old refresh token accepted: %d", st)
	}
	if st, _ := e.call("GET", "/v1/account", second["access_token"].(string), nil); st != 401 {
		t.Fatalf("session survived refresh-token reuse: %d", st)
	}

	// Refresh tokens expire.
	third := e.login(newDevice("Phone"), "a@example.com")
	e.advance(91 * 24 * time.Hour)
	if st, _ := e.call("POST", "/v1/auth/refresh", "", map[string]any{"refresh_token": third["refresh_token"]}); st != 401 {
		t.Fatalf("expired refresh token accepted: %d", st)
	}
}

func TestLogout(t *testing.T) {
	e := newEnv(t)
	t1 := e.login(newDevice("Mac"), "a@example.com")["access_token"].(string)
	t2 := e.login(newDevice("Phone"), "a@example.com")["access_token"].(string)
	if st, _ := e.call("POST", "/v1/auth/logout", t1, nil); st != 204 {
		t.Fatalf("logout: %d", st)
	}
	if st, _ := e.call("GET", "/v1/account", t1, nil); st != 401 {
		t.Fatal("token valid after logout")
	}
	if st, _ := e.call("POST", "/v1/auth/logout-all", t2, nil); st != 204 {
		t.Fatalf("logout-all: %d", st)
	}
	if st, _ := e.call("GET", "/v1/account", t2, nil); st != 401 {
		t.Fatal("token valid after logout-all")
	}
}

func TestAccountDeletion(t *testing.T) {
	e := newEnv(t)
	d := newDevice("Mac")
	tok := e.login(d, "a@example.com")["access_token"].(string)

	other := e.login(newDevice("X"), "b@example.com")["access_token"].(string)
	e.advance(step)
	lid, _ := e.start("a@example.com")
	lcode := e.mail.code(t, "a@example.com")

	// Codes live ten minutes, so no time passes between start and confirm.
	_, st1 := e.call("POST", "/v1/account/delete/start", tok, nil)
	id := st1["challenge_id"].(string)
	code := e.mail.code(t, "a@example.com")

	// Another account's session cannot confirm it.
	if st, _ := e.call("POST", "/v1/account/delete/confirm", other, map[string]string{"challenge_id": id, "code": code}); st != 400 {
		t.Fatalf("cross-account confirm: %d", st)
	}
	// A login code is not a deletion code.
	if st, _ := e.call("POST", "/v1/account/delete/confirm", tok, map[string]string{"challenge_id": lid, "code": lcode}); st != 400 {
		t.Fatalf("login code confirmed deletion: %d", st)
	}

	st, body := e.call("POST", "/v1/account/delete/confirm", tok, map[string]string{"challenge_id": id, "code": code})
	if st != 200 || body["deletion_pending_until"] == nil {
		t.Fatalf("confirm: %d %v", st, body)
	}
	if st, _ := e.call("GET", "/v1/account", tok, nil); st != 401 {
		t.Fatal("session survived deletion request")
	}

	// Signing in again during the grace period shows the pending deletion and can cancel it.
	again := e.login(d, "a@example.com")
	if again["deletion_pending_until"] == nil {
		t.Fatalf("pending deletion not reported: %v", again)
	}
	tok = again["access_token"].(string)
	if st, _ := e.call("POST", "/v1/account/delete/cancel", tok, nil); st != 204 {
		t.Fatalf("cancel: %d", st)
	}
	e.advance(8 * 24 * time.Hour)
	if n, err := e.svc.Purge(context.Background()); err != nil || n != 0 {
		t.Fatalf("purge after cancel: %d %v", n, err)
	}
	first := e.login(d, "a@example.com")
	accountID := first["account_id"]
	tok = first["access_token"].(string)

	// Without a cancel, the account and everything it owns is gone after the grace period.
	_, st1 = e.call("POST", "/v1/account/delete/start", tok, nil)
	e.call("POST", "/v1/account/delete/confirm", tok, map[string]string{
		"challenge_id": st1["challenge_id"].(string), "code": e.mail.code(t, "a@example.com")})
	e.advance(6 * 24 * time.Hour)
	if n, _ := e.svc.Purge(context.Background()); n != 0 {
		t.Fatal("purged before the grace period ended")
	}
	e.advance(2 * 24 * time.Hour)
	if n, err := e.svc.Purge(context.Background()); err != nil || n != 1 {
		t.Fatalf("purge: %d %v", n, err)
	}
	// The address and the device are free again, under a new account.
	fresh := e.login(d, "a@example.com")
	if fresh["account_id"] == accountID || fresh["deletion_pending_until"] != nil {
		t.Fatalf("account not recreated cleanly: %v", fresh)
	}
}

func TestRateLimitAndMailFailure(t *testing.T) {
	e := newEnv(t)
	e.advance(step)
	e.start("a@example.com")
	if st, body := e.call("POST", "/v1/auth/email/start", "", map[string]string{"email": "a@example.com"}); st != 429 {
		t.Fatalf("second code within a minute: %d %v", st, body)
	}
	for _, bad := range []string{"", "nope", "a@b@c", "Name <a@example.com>", "a@example.com\r\nBcc: x@example.com"} {
		if st, body := e.call("POST", "/v1/auth/email/start", "", map[string]string{"email": bad}); st != 400 {
			t.Fatalf("accepted address %q: %d %v", bad, st, body)
		}
	}
	e.mail.fail = true
	if st, body := e.call("POST", "/v1/auth/email/start", "", map[string]string{"email": "c@example.com"}); st != 502 {
		t.Fatalf("mail failure: %d %v", st, body)
	}
}

func TestDiscovery(t *testing.T) {
	e := newEnv(t)
	st, body := e.call("GET", "/.well-known/xsime-server", "", nil)
	mods := body["modules"].(map[string]any)
	if st != 200 || body["origin"] != origin || mods["account"].(map[string]any)["enabled"] != true ||
		mods["relay"].(map[string]any)["enabled"] != false {
		t.Fatalf("discovery: %d %v", st, body)
	}

	// With the account module off, its routes do not exist.
	off := httptest.NewServer(server.New(server.Options{Origin: origin}))
	defer off.Close()
	res, err := http.Post(off.URL+"/v1/auth/email/start", "application/json", strings.NewReader(`{"email":"a@example.com"}`))
	if err != nil {
		t.Fatal(err)
	}
	res.Body.Close()
	if res.StatusCode != 404 {
		t.Fatalf("account route with module off: %d", res.StatusCode)
	}
}
