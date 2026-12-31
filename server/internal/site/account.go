package site

import (
	"bytes"
	"crypto/hmac"
	"crypto/pbkdf2"
	"crypto/sha256"
	"crypto/subtle"
	"net/http"
	"net/mail"
	"net/url"
	"regexp"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"
)

const (
	clientID    = "xsime"
	clientName  = "犀术IME"
	redirectURI = "xsime://sign-in"

	day            = int64(24 * time.Hour / time.Millisecond)
	visitDays      = 30
	codeMinutes    = 5
	accessSeconds  = 3600
	refreshDays    = 90
	maxSignIns     = 20
	maxVisits      = 20
	maxPassword    = 256
	passwordRounds = 600_000
	// A refresh token that was used up may, for this long, be a late request of
	// the app's own. After that, showing it again means somebody copied it.
	lateMs = int64(2 * time.Minute / time.Millisecond)
)

type account struct {
	id                     int64
	email, tag             string
	member                 bool
	epoch, change, cleared int64
}

// visit is a browser on the server's pages.
type visit struct {
	token   []byte
	csrf    string
	account *account
}

// signin is an app that signed in. device is the id of the device it registered, or empty.
type signin struct {
	id      int64
	account *account
	device  string
}

func (s *Site) accountByID(id int64) *account {
	a := &account{id: id}
	if !s.one("SELECT email, tag, member, epoch, change, cleared FROM accounts WHERE id = ?", args(id), &a.email, &a.tag, &a.member, &a.epoch, &a.change, &a.cleared) {
		return nil
	}
	return a
}

// described is the account as an answer names it. Every account of this server
// may send between its devices and keep its settings in step, for good.
func (a *account) described() map[string]any {
	var membership any
	if a.member {
		membership = map[string]any{"plan": "member", "until": nil, "entitlements": []string{"relay", "sync"}}
	}
	return map[string]any{"email": a.email, "identities": []any{}, "membership": membership, "improve": false}
}

// rounds is passwordRounds, except in this package's own tests.
var rounds = passwordRounds

func passwordHash(password string, salt []byte) []byte {
	key, err := pbkdf2.Key(sha256.New, password, salt, rounds, 32)
	if err != nil {
		panic(err)
	}
	return key
}

// saltOf is the salt an account's password was hashed with. The arithmetic is
// also done for an account that is not there, with a salt of its own, so that
// the time an answer takes says nothing.
func (s *Site) saltOf(id int64) []byte {
	salt := []byte("no such account.")
	if id != 0 {
		s.one("SELECT salt FROM accounts WHERE id = ?", args(id), &salt)
	}
	return salt
}

// isPassword says whether key, made with salt, is the account's password now.
// The salt is compared too: the password may have changed since it was read.
func (s *Site) isPassword(id int64, salt, key []byte) bool {
	var now, stored []byte
	found := id != 0 && s.one("SELECT salt, password FROM accounts WHERE id = ?", args(id), &now, &stored)
	return subtle.ConstantTimeCompare(key, stored) == 1 && found && bytes.Equal(salt, now)
}

func newSalt() []byte {
	salt, _ := decode(random(16))
	return salt
}

func goodPassword(password string) bool {
	return utf8.RuneCountInString(password) >= 8 && len(password) <= maxPassword
}

// tried cuts a password somebody offers to the longest one an account can have:
// a longer one is wrong anyway, and megabytes are not worth hashing.
func tried(password string) string {
	if len(password) > maxPassword+1 {
		return password[:maxPassword+1]
	}
	return password
}

// normalEmail is the address in lowercase, or empty when it is not one.
func normalEmail(text string) string {
	text = strings.ToLower(strings.TrimSpace(text))
	parsed, err := mail.ParseAddress(text)
	if err != nil || parsed.Address != text || len(text) > 254 || !strings.Contains(text[strings.LastIndex(text, "@")+1:], ".") {
		return ""
	}
	return text
}

// Pages

func (s *Site) cookieName() string {
	if s.secure {
		return "__Host-xsime-visit"
	}
	return "xsime-visit"
}

// csrfOf is the value a page must send back with what it changes. It is made
// from the browser's cookie and a secret of this server, so a browser that has
// only looked at a page costs the server nothing to remember.
func (s *Site) csrfOf(cookie string) string {
	if s.pageSecret == nil {
		var kept string
		if !s.one("SELECT value FROM meta WHERE name = 'page-secret'", nil, &kept) {
			kept = random(32)
			s.exec("INSERT INTO meta (name, value) VALUES ('page-secret', ?)", kept)
		}
		s.pageSecret = []byte(kept)
	}
	mac := hmac.New(sha256.New, s.pageSecret)
	mac.Write([]byte(cookie))
	return b64.EncodeToString(mac.Sum(nil)[:18])
}

// visitOf is the browser a request comes from, by its cookie. There is a row
// for it only while somebody is signed in there.
func (s *Site) visitOf(r *http.Request) *visit {
	cookie, err := r.Cookie(s.cookieName())
	if err != nil || len(cookie.Value) < 32 || len(cookie.Value) > 64 {
		return nil
	}
	v := &visit{token: hashOf(cookie.Value), csrf: s.csrfOf(cookie.Value)}
	var id int64
	if s.one("SELECT account FROM visits WHERE token = ? AND expires > ?", args(v.token, s.nowMs()), &id) {
		v.account = s.accountByID(id)
	}
	return v
}

// fromPage finds the visit, and for anything that changes something makes sure
// it comes from this server's own page.
func (s *Site) fromPage(c *call) *refusal {
	c.visit = s.visitOf(c.r)
	if c.r.Method == http.MethodPost {
		if c.visit == nil || c.r.Header.Get("Origin") != s.cfg.Origin ||
			subtle.ConstantTimeCompare([]byte(c.r.Header.Get("X-RSSD-CSRF")), []byte(c.visit.csrf)) != 1 {
			return refuse(http.StatusForbidden, "account_page_expired", "Open the page again.")
		}
	}
	return nil
}

// page is a route a page of this server calls: the browser's cookie says who it is.
func (s *Site) page(next route) http.HandlerFunc {
	return s.handle(func(c *call) (any, *refusal) {
		if no := s.fromPage(c); no != nil {
			return nil, no
		}
		return next(c)
	})
}

// slowPage is a page's route with a password in it; see `slow`.
func (s *Site) slowPage(first func(c *call) ([]hashing, *refusal), then func(c *call, keys [][]byte) (any, *refusal)) http.HandlerFunc {
	return s.slow(func(c *call) ([]hashing, *refusal) {
		if no := s.fromPage(c); no != nil {
			return nil, no
		}
		return first(c)
	}, func(c *call, keys [][]byte) (any, *refusal) {
		// Who is signed in on the page may have changed while the keys were made.
		if no := s.fromPage(c); no != nil {
			return nil, no
		}
		return then(c, keys)
	})
}

func (s *Site) session(c *call) (any, *refusal) {
	if c.visit == nil {
		token := random(32)
		c.visit = &visit{token: hashOf(token), csrf: s.csrfOf(token)}
		http.SetCookie(c.w, &http.Cookie{Name: s.cookieName(), Value: token, Path: "/", MaxAge: visitDays * 86400, HttpOnly: true, Secure: s.secure, SameSite: http.SameSiteLaxMode})
	}
	answer := s.visitState(c.visit)
	answer["csrf"] = c.visit.csrf
	answer["registration"] = s.cfg.Registration
	answer["server"] = s.host
	return answer, nil
}

func (s *Site) visitState(v *visit) map[string]any {
	if v.account == nil {
		return map[string]any{"signedIn": false, "account": nil}
	}
	return map[string]any{"signedIn": true, "account": v.account.described()}
}

// enter signs the browser in. An account keeps its 20 most recent browsers.
func (s *Site) enter(v *visit, id int64) map[string]any {
	s.exec("INSERT OR REPLACE INTO visits (token, csrf, account, expires) VALUES (?, '', ?, ?)", v.token, id, s.nowMs()+visitDays*day)
	s.exec("DELETE FROM visits WHERE account = ? AND token NOT IN (SELECT token FROM visits WHERE account = ? ORDER BY expires DESC, rowid DESC LIMIT ?)", id, id, maxVisits)
	v.account = s.accountByID(id)
	return s.visitState(v)
}

func tooMany() *refusal {
	return refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many attempts. Try again later.")
}

func (s *Site) taken(email string) *refusal {
	if s.one("SELECT 1 FROM accounts WHERE email = ?", args(email), new(int)) {
		return refuse(http.StatusConflict, "account_email_taken", "This address has an account already.")
	}
	return nil
}

func (s *Site) register(c *call) ([]hashing, *refusal) {
	if s.cfg.Registration == "closed" {
		return nil, refuse(http.StatusForbidden, "account_registration_closed", "This server takes no new accounts.")
	}
	if !s.allow("register "+s.address(c.r), 10, time.Hour) {
		return nil, tooMany()
	}
	if s.cfg.Registration == "code" {
		code, _ := s.registrationCode()
		if subtle.ConstantTimeCompare([]byte(strings.ToUpper(strings.TrimSpace(c.text("code")))), []byte(code)) != 1 {
			return nil, refuse(http.StatusForbidden, "account_registration_code", "The registration code is not correct.")
		}
	}
	email, password := normalEmail(c.text("email")), c.text("password")
	if email == "" {
		return nil, refuse(http.StatusBadRequest, "account_invalid_email", "This is not an e-mail address.")
	}
	if !goodPassword(password) {
		return nil, refuse(http.StatusBadRequest, "account_weak_password", "The password needs at least 8 characters.")
	}
	if no := s.taken(email); no != nil {
		return nil, no
	}
	c.salts = [][]byte{newSalt()}
	return []hashing{{password, c.salts[0]}}, nil
}

func (s *Site) registered(c *call, keys [][]byte) (any, *refusal) {
	email := normalEmail(c.text("email"))
	// Somebody else may have taken the address while the key was made.
	if no := s.taken(email); no != nil {
		return nil, no
	}
	id := s.insert("INSERT INTO accounts (email, tag, salt, password, created) VALUES (?, ?, ?, ?, ?)", email, random(18), c.salts[0], keys[0], s.nowMs())
	return s.enter(c.visit, id), nil
}

// signIn counts attempts three ways. From one place: 30 in a quarter of an
// hour, whatever the address. At one address from one place: 10. At one address
// from everywhere: 100, which is what stops a guesser with many places, and is
// far more than strangers who know the address can use up to keep its owner out.
func (s *Site) signIn(c *call) ([]hashing, *refusal) {
	email, from := normalEmail(c.text("email")), s.address(c.r)
	if !s.allow("sign-in "+from, 30, 15*time.Minute) || !s.allow("sign-in to "+email+" "+from, 10, 15*time.Minute) ||
		!s.allow("sign-in to "+email, 100, 15*time.Minute) {
		return nil, tooMany()
	}
	s.one("SELECT id FROM accounts WHERE email = ?", args(email), &c.account)
	c.salts = [][]byte{s.saltOf(c.account)}
	return []hashing{{tried(c.text("password")), c.salts[0]}}, nil
}

func (s *Site) signedIn(c *call, keys [][]byte) (any, *refusal) {
	if !s.isPassword(c.account, c.salts[0], keys[0]) {
		return nil, refuse(http.StatusBadRequest, "account_wrong_credentials", "The address or the password is not correct.")
	}
	return s.enter(c.visit, c.account), nil
}

func (s *Site) signOut(c *call) (any, *refusal) {
	s.exec("DELETE FROM visits WHERE token = ?", c.visit.token)
	return map[string]any{"signedIn": false, "account": nil}, nil
}

// password changes the password, and signs every app and every other browser out.
func (s *Site) password(c *call) ([]hashing, *refusal) {
	if c.visit.account == nil {
		return nil, refuse(http.StatusUnauthorized, "account_sign_in_required", "Sign in first.")
	}
	if !goodPassword(c.text("password")) {
		return nil, refuse(http.StatusBadRequest, "account_weak_password", "The password needs at least 8 characters.")
	}
	work, no := s.passwordOf(c, c.visit.account.id, c.text("current"))
	if no != nil {
		return nil, no
	}
	c.salts = append(c.salts, newSalt())
	return append(work, hashing{c.text("password"), c.salts[1]}), nil
}

func (s *Site) passwordChanged(c *call, keys [][]byte) (any, *refusal) {
	if c.visit.account == nil || c.visit.account.id != c.account {
		return nil, refuse(http.StatusUnauthorized, "account_sign_in_required", "Sign in first.")
	}
	if !s.isPassword(c.account, c.salts[0], keys[0]) {
		return nil, refuse(http.StatusBadRequest, "account_wrong_password", "The password is not correct.")
	}
	s.exec("UPDATE accounts SET salt = ?, password = ? WHERE id = ?", c.salts[1], keys[1], c.account)
	s.endSignInsOf(c.account)
	s.exec("DELETE FROM visits WHERE account = ? AND token <> ?", c.account, c.visit.token)
	return s.visitState(c.visit), nil
}

// passwordOf is the first half of asking somebody who is signed in for their
// password again: at most ten times in a quarter of an hour.
func (s *Site) passwordOf(c *call, id int64, password string) ([]hashing, *refusal) {
	if !s.allow("password of "+strconv.FormatInt(id, 10), 10, 15*time.Minute) {
		return nil, tooMany()
	}
	c.account, c.salts = id, [][]byte{s.saltOf(id)}
	return []hashing{{tried(password), c.salts[0]}}, nil
}

var challengeShape = regexp.MustCompile(`^[A-Za-z0-9_-]{43}$`)
var verifierShape = regexp.MustCompile(`^[A-Za-z0-9._~-]{43,128}$`)

// asked checks what an app put in the address of the sign-in page.
func (s *Site) asked(c *call) *refusal {
	if c.text("clientId") != clientID || c.text("redirectUri") != redirectURI {
		return refuse(http.StatusBadRequest, "account_client_unknown", "This server does not know the application that asks.")
	}
	if c.text("codeChallengeMethod") != "S256" || !challengeShape.MatchString(c.text("codeChallenge")) || c.text("state") == "" || len(c.text("state")) > 512 {
		return refuse(http.StatusBadRequest, "account_invalid_request", "The application asked in a way this server does not understand.")
	}
	return nil
}

func (s *Site) authorizeCheck(c *call) (any, *refusal) {
	if no := s.asked(c); no != nil {
		return nil, no
	}
	answer := s.visitState(c.visit)
	answer["client"] = map[string]any{"id": clientID, "name": clientName}
	return answer, nil
}

func (s *Site) authorize(c *call) (any, *refusal) {
	if no := s.asked(c); no != nil {
		return nil, no
	}
	if c.visit.account == nil {
		return nil, refuse(http.StatusUnauthorized, "account_sign_in_required", "Sign in first.")
	}
	if !s.allow("authorize "+strconv.FormatInt(c.visit.account.id, 10), 20, time.Hour) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many sign-ins. Try again later.")
	}
	code := random(32)
	s.exec("INSERT INTO codes (code, account, challenge, expires) VALUES (?, ?, ?, ?)", hashOf(code), c.visit.account.id, c.text("codeChallenge"), s.nowMs()+codeMinutes*60_000)
	return map[string]any{"callback": redirectURI + "?code=" + url.QueryEscape(code) + "&state=" + url.QueryEscape(c.text("state"))}, nil
}

// Apps

func invalidToken() *refusal {
	return refuse(http.StatusUnauthorized, "account_token_invalid", "Sign in again.")
}

// authenticate finds the sign-in an access token belongs to.
func (s *Site) authenticate(r *http.Request) (*signin, *refusal) {
	token, found := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if !found || token == "" {
		return nil, invalidToken()
	}
	access, now := hashOf(token), s.nowMs()
	in := &signin{}
	var id, expires, used int64
	if !s.one("SELECT id, account, access_expires, used FROM signins WHERE access = ?", args(access), &in.id, &id, &expires, &used) || expires <= now {
		return nil, invalidToken()
	}
	// The first use of a pair says which of the answers to a refresh the app got.
	var beside []byte
	var confirmed bool
	if s.one("SELECT token, confirmed FROM refresh WHERE access = ? AND signin = ?", args(access, in.id), &beside, &confirmed) && !confirmed {
		s.confirm(beside)
	}
	s.one("SELECT id FROM devices WHERE signin = ?", args(in.id), &in.device)
	// When it was last seen, to within five minutes.
	if now-used > 5*60_000 {
		s.exec("UPDATE signins SET used = ? WHERE id = ?", now, in.id)
		s.exec("UPDATE devices SET seen = ? WHERE signin = ?", now, in.id)
	}
	if in.account = s.accountByID(id); in.account == nil {
		return nil, invalidToken()
	}
	return in, nil
}

// client is a route an app calls with its access token.
func (s *Site) client(next route) http.HandlerFunc {
	return s.handle(func(c *call) (any, *refusal) {
		in, no := s.authenticate(c.r)
		if no != nil {
			return nil, no
		}
		c.signin = in
		return next(c)
	})
}

// confirm marks a pair of tokens as the one the app went on with: the token it
// was given for, and the refresh tokens of the other answers, are used up.
func (s *Site) confirm(token []byte) {
	var parent []byte
	s.one("SELECT parent FROM refresh WHERE token = ?", args(token), &parent)
	s.exec("UPDATE refresh SET confirmed = 1 WHERE token = ?", token)
	if parent != nil {
		s.exec("UPDATE refresh SET spent = ? WHERE spent IS NULL AND (token = ? OR (parent = ? AND token <> ?))", s.nowMs(), parent, parent, token)
	}
}

// issue gives a sign-in a new pair of tokens. Its access token becomes the good one.
func (s *Site) issue(id int64, parent []byte, a *account) map[string]any {
	access, refresh, now := "xsat_"+random(32), "xsrt_"+random(32), s.nowMs()
	s.exec("INSERT INTO refresh (token, signin, parent, access, confirmed, expires) VALUES (?, ?, ?, ?, ?, ?)",
		hashOf(refresh), id, parent, hashOf(access), parent == nil, now+refreshDays*day)
	s.exec("UPDATE signins SET access = ?, access_expires = ?, used = ? WHERE id = ?", hashOf(access), now+accessSeconds*1000, now, id)
	s.exec("UPDATE devices SET seen = ? WHERE signin = ?", now, id)
	return map[string]any{"tokenType": "Bearer", "accessToken": access, "expiresIn": accessSeconds, "refreshToken": refresh, "account": a.described()}
}

func (s *Site) token(c *call) (any, *refusal) {
	if !s.allow("token "+s.address(c.r), 60, 15*time.Minute) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many requests. Try again later.")
	}
	if c.text("clientId") != clientID {
		return nil, refuse(http.StatusBadRequest, "account_client_unknown", "This server does not know the application that asks.")
	}
	invalid := refuse(http.StatusBadRequest, "account_grant_invalid", "Sign in again.")
	now := s.nowMs()
	switch c.text("grantType") {
	case "authorization_code":
		if c.text("redirectUri") != redirectURI {
			return nil, refuse(http.StatusBadRequest, "account_client_unknown", "This server does not know the application that asks.")
		}
		// The first attempt spends a code, right or wrong.
		code := hashOf(c.text("code"))
		var id, expires int64
		var challenge string
		found := s.one("SELECT account, challenge, expires FROM codes WHERE code = ?", args(code), &id, &challenge, &expires)
		s.exec("DELETE FROM codes WHERE code = ?", code)
		verifier := c.text("codeVerifier")
		proof := sha256.Sum256([]byte(verifier))
		a := s.accountByID(id)
		if !found || expires <= now || a == nil || !verifierShape.MatchString(verifier) || subtle.ConstantTimeCompare([]byte(b64.EncodeToString(proof[:])), []byte(challenge)) != 1 {
			return nil, invalid
		}
		name := []rune(strings.TrimSpace(c.text("deviceName")))
		if len(name) > 80 {
			name = name[:80]
		}
		in := s.insert("INSERT INTO signins (account, device_name, access, access_expires, used) VALUES (?, ?, x'', 0, ?)", id, string(name), now)
		answer := s.issue(in, nil, a)
		// An account keeps its 20 most recently used sign-ins.
		var over []int64
		s.each("SELECT id FROM signins WHERE account = ? ORDER BY used DESC, id DESC LIMIT -1 OFFSET ?", args(id, maxSignIns), func(scan func(...any)) {
			var one int64
			scan(&one)
			over = append(over, one)
		})
		for _, one := range over {
			s.endSignIn(one, "signed_out", false)
		}
		return answer, nil

	case "refresh_token":
		token := hashOf(c.text("refreshToken"))
		var in, expires int64
		var spent *int64
		var confirmed bool
		if !s.one("SELECT signin, confirmed, spent, expires FROM refresh WHERE token = ?", args(token), &in, &confirmed, &spent, &expires) {
			var reason string
			if s.one("SELECT reason FROM ended WHERE token = ? AND until > ?", args(token, now), &reason) {
				return nil, refuse(http.StatusBadRequest, "account_grant_invalid", "Sign in again.").with("reason", reason)
			}
			return nil, invalid
		}
		if expires <= now {
			return nil, invalid
		}
		if spent != nil {
			if now-*spent < lateMs {
				return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Try again in a moment.")
			}
			// Somebody else has this token: nobody goes on with this sign-in.
			s.endSignIn(in, "signed_out", false)
			return nil, invalid
		}
		if !confirmed {
			s.confirm(token)
		}
		var id int64
		s.one("SELECT account FROM signins WHERE id = ?", args(in), &id)
		a := s.accountByID(id)
		if a == nil {
			return nil, invalid
		}
		return s.issue(in, token, a), nil
	}
	return nil, refuse(http.StatusBadRequest, "account_invalid_request", "Unknown grant type.")
}

// revoke signs an app out. Any refresh token the sign-in has had will do.
func (s *Site) revoke(c *call) (any, *refusal) {
	var in int64
	if s.one("SELECT signin FROM refresh WHERE token = ?", args(hashOf(c.text("refreshToken"))), &in) {
		s.endSignIn(in, "signed_out", false)
	}
	return map[string]any{"revoked": true}, nil
}

func (s *Site) me(c *call) (any, *refusal) {
	return map[string]any{"account": c.signin.account.described(), "client": map[string]any{"id": clientID}}, nil
}

// endSignIn ends an app's sign-in: its tokens are dead, its stream is told, and
// unless another sign-in takes the device over, the device and what waits for it go.
func (s *Site) endSignIn(id int64, reason string, keepDevice bool) {
	var owner int64
	if !s.one("SELECT account FROM signins WHERE id = ?", args(id), &owner) {
		return
	}
	if reason == "device_removed" {
		s.exec("INSERT OR REPLACE INTO ended (token, reason, until) SELECT token, ?, expires FROM refresh WHERE signin = ?", reason, id)
	}
	s.exec("DELETE FROM refresh WHERE signin = ?", id)
	s.exec("DELETE FROM signins WHERE id = ?", id)
	var device string
	if !keepDevice && s.one("SELECT id FROM devices WHERE signin = ?", args(id), &device) {
		s.exec("DELETE FROM envelopes WHERE account = ? AND recipient = ?", owner, device)
		s.exec("DELETE FROM devices WHERE account = ? AND id = ?", owner, device)
		s.hub.toAccount(owner, event{"devices", map[string]any{}})
	}
	s.hub.end(id, reason)
}

func (s *Site) endSignInsOf(owner int64) {
	var all []int64
	s.each("SELECT id FROM signins WHERE account = ?", args(owner), func(scan func(...any)) {
		var id int64
		scan(&id)
		all = append(all, id)
	})
	for _, id := range all {
		s.endSignIn(id, "signed_out", false)
	}
}

// deleteAccount is asked by a page or by an app. Either way the password is asked again.
func (s *Site) deleteAccount(c *call) ([]hashing, *refusal) {
	var a *account
	if c.r.Header.Get("Authorization") != "" {
		in, no := s.authenticate(c.r)
		if no != nil {
			return nil, no
		}
		a = in.account
	} else {
		c.visit = s.visitOf(c.r)
		if c.visit == nil || c.visit.account == nil || c.r.Header.Get("Origin") != s.cfg.Origin ||
			subtle.ConstantTimeCompare([]byte(c.r.Header.Get("X-RSSD-CSRF")), []byte(c.visit.csrf)) != 1 {
			return nil, refuse(http.StatusUnauthorized, "account_sign_in_required", "Sign in first.")
		}
		a = c.visit.account
	}
	return s.passwordOf(c, a.id, c.text("password"))
}

func (s *Site) accountDeleted(c *call, keys [][]byte) (any, *refusal) {
	if !s.isPassword(c.account, c.salts[0], keys[0]) {
		return nil, refuse(http.StatusBadRequest, "account_wrong_password", "The password is not correct.")
	}
	s.removeAccount(c.account)
	return map[string]any{"deleted": true, "signedIn": false, "account": nil}, nil
}

func (s *Site) removeAccount(id int64) {
	s.endSignInsOf(id)
	for _, table := range []string{"visits", "codes", "devices", "removed", "envelopes", "objects"} {
		s.exec("DELETE FROM "+table+" WHERE account = ?", id)
	}
	s.exec("DELETE FROM accounts WHERE id = ?", id)
}

func (s *Site) accountRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /api/account/session", s.page(s.session))
	mux.HandleFunc("POST /api/account/register", s.slowPage(s.register, s.registered))
	mux.HandleFunc("POST /api/account/sign-in", s.slowPage(s.signIn, s.signedIn))
	mux.HandleFunc("POST /api/account/sign-out", s.page(s.signOut))
	mux.HandleFunc("POST /api/account/password", s.slowPage(s.password, s.passwordChanged))
	mux.HandleFunc("POST /api/account/authorize/check", s.page(s.authorizeCheck))
	mux.HandleFunc("POST /api/account/authorize", s.page(s.authorize))
	mux.HandleFunc("POST /api/account/token", s.handle(s.token))
	mux.HandleFunc("POST /api/account/token/revoke", s.handle(s.revoke))
	mux.HandleFunc("GET /api/account/me", s.client(s.me))
	mux.HandleFunc("POST /api/account/delete", s.slow(s.deleteAccount, s.accountDeleted))
}

// registrationCode is what somebody needs to make an account here. It is made
// when it is first asked for and kept with the data; made says this was that time.
func (s *Site) registrationCode() (code string, made bool) {
	if s.one("SELECT value FROM meta WHERE name = 'registration-code'", nil, &code) {
		return code, false
	}
	return s.newRegistrationCode(), true
}

// newRegistrationCode replaces the code. The one before stops working at once.
func (s *Site) newRegistrationCode() string {
	raw := strings.ToUpper(strings.NewReplacer("-", "X", "_", "Y").Replace(random(9)))
	code := raw[:4] + "-" + raw[4:8] + "-" + raw[8:12]
	s.exec("INSERT OR REPLACE INTO meta (name, value) VALUES ('registration-code', ?)", code)
	return code
}
