package site

import (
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

func passwordHash(password string, salt []byte) []byte {
	key, err := pbkdf2.Key(sha256.New, password, salt, passwordRounds, 32)
	if err != nil {
		panic(err)
	}
	return key
}

// hasPassword also does the work for an account that is not there, so that the
// time an answer takes says nothing.
func (s *Site) hasPassword(id int64, password string) bool {
	salt, stored := []byte("no such account."), []byte{}
	found := id != 0 && s.one("SELECT salt, password FROM accounts WHERE id = ?", args(id), &salt, &stored)
	return subtle.ConstantTimeCompare(passwordHash(password, salt), stored) == 1 && found
}

func (s *Site) setPassword(id int64, password string) {
	salt, _ := decode(random(16))
	s.exec("UPDATE accounts SET salt = ?, password = ? WHERE id = ?", salt, passwordHash(password, salt), id)
}

func goodPassword(password string) bool {
	return utf8.RuneCountInString(password) >= 8 && len(password) <= 256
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

func (s *Site) visitOf(r *http.Request) *visit {
	cookie, err := r.Cookie(s.cookieName())
	if err != nil {
		return nil
	}
	v := &visit{token: hashOf(cookie.Value)}
	var id *int64
	if !s.one("SELECT csrf, account FROM visits WHERE token = ? AND expires > ?", args(v.token, s.nowMs()), &v.csrf, &id) {
		return nil
	}
	if id != nil {
		v.account = s.accountByID(*id)
	}
	return v
}

// page is a route a page of this server calls: the browser's cookie says who it
// is, and anything that changes something must come from this server's own page.
func (s *Site) page(next route) http.HandlerFunc {
	return s.handle(func(c *call) (any, *refusal) {
		c.visit = s.visitOf(c.r)
		if c.r.Method == http.MethodPost {
			if c.visit == nil || c.r.Header.Get("Origin") != s.cfg.Origin ||
				subtle.ConstantTimeCompare([]byte(c.r.Header.Get("X-RSSD-CSRF")), []byte(c.visit.csrf)) != 1 {
				return nil, refuse(http.StatusForbidden, "account_page_expired", "Open the page again.")
			}
		}
		return next(c)
	})
}

func (s *Site) session(c *call) (any, *refusal) {
	if c.visit == nil {
		// Every browser that comes without a cookie gets a row: not more of them than people could be.
		if !s.allow("visit "+s.address(c.r), 120, time.Hour) {
			return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many requests. Try again later.")
		}
		token := random(32)
		c.visit = &visit{token: hashOf(token), csrf: random(24)}
		s.exec("INSERT INTO visits (token, csrf, expires) VALUES (?, ?, ?)", c.visit.token, c.visit.csrf, s.nowMs()+visitDays*day)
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

func (s *Site) enter(v *visit, id int64) map[string]any {
	s.exec("UPDATE visits SET account = ? WHERE token = ?", id, v.token)
	v.account = s.accountByID(id)
	return s.visitState(v)
}

func (s *Site) register(c *call) (any, *refusal) {
	if s.cfg.Registration == "closed" {
		return nil, refuse(http.StatusForbidden, "account_registration_closed", "This server takes no new accounts.")
	}
	if !s.allow("register "+s.address(c.r), 10, time.Hour) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many attempts. Try again later.")
	}
	if s.cfg.Registration == "code" && subtle.ConstantTimeCompare([]byte(strings.ToUpper(strings.TrimSpace(c.text("code")))), []byte(s.registrationCode())) != 1 {
		return nil, refuse(http.StatusForbidden, "account_registration_code", "The registration code is not correct.")
	}
	email, password := normalEmail(c.text("email")), c.text("password")
	if email == "" {
		return nil, refuse(http.StatusBadRequest, "account_invalid_email", "This is not an e-mail address.")
	}
	if !goodPassword(password) {
		return nil, refuse(http.StatusBadRequest, "account_weak_password", "The password needs at least 8 characters.")
	}
	if s.one("SELECT 1 FROM accounts WHERE email = ?", args(email), new(int)) {
		return nil, refuse(http.StatusConflict, "account_email_taken", "This address has an account already.")
	}
	id := s.insert("INSERT INTO accounts (email, tag, salt, password, created) VALUES (?, ?, x'', x'', ?)", email, random(18), s.nowMs())
	s.setPassword(id, password)
	return s.enter(c.visit, id), nil
}

func (s *Site) signIn(c *call) (any, *refusal) {
	email := normalEmail(c.text("email"))
	if !s.allow("sign-in "+s.address(c.r), 30, 15*time.Minute) || !s.allow("sign-in to "+email, 10, 15*time.Minute) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many attempts. Try again later.")
	}
	var id int64
	s.one("SELECT id FROM accounts WHERE email = ?", args(email), &id)
	if !s.hasPassword(id, c.text("password")) {
		return nil, refuse(http.StatusBadRequest, "account_wrong_credentials", "The address or the password is not correct.")
	}
	return s.enter(c.visit, id), nil
}

func (s *Site) signOut(c *call) (any, *refusal) {
	s.exec("UPDATE visits SET account = NULL WHERE token = ?", c.visit.token)
	return map[string]any{"signedIn": false, "account": nil}, nil
}

// password changes the password, and signs every app and every other browser out.
func (s *Site) password(c *call) (any, *refusal) {
	if c.visit.account == nil {
		return nil, refuse(http.StatusUnauthorized, "account_sign_in_required", "Sign in first.")
	}
	id := c.visit.account.id
	if no := s.checkPassword(id, c.text("current")); no != nil {
		return nil, no
	}
	if !goodPassword(c.text("password")) {
		return nil, refuse(http.StatusBadRequest, "account_weak_password", "The password needs at least 8 characters.")
	}
	s.setPassword(id, c.text("password"))
	s.endSignInsOf(id)
	s.exec("DELETE FROM visits WHERE account = ? AND token <> ?", id, c.visit.token)
	return s.visitState(c.visit), nil
}

func (s *Site) checkPassword(id int64, password string) *refusal {
	if !s.allow("password of "+strconv.FormatInt(id, 10), 10, 15*time.Minute) {
		return refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many attempts. Try again later.")
	}
	if !s.hasPassword(id, password) {
		return refuse(http.StatusBadRequest, "account_wrong_password", "The password is not correct.")
	}
	return nil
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
func (s *Site) deleteAccount(c *call) (any, *refusal) {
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
	if no := s.checkPassword(a.id, c.text("password")); no != nil {
		return nil, no
	}
	s.removeAccount(a.id)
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
	mux.HandleFunc("POST /api/account/register", s.page(s.register))
	mux.HandleFunc("POST /api/account/sign-in", s.page(s.signIn))
	mux.HandleFunc("POST /api/account/sign-out", s.page(s.signOut))
	mux.HandleFunc("POST /api/account/password", s.page(s.password))
	mux.HandleFunc("POST /api/account/authorize/check", s.page(s.authorizeCheck))
	mux.HandleFunc("POST /api/account/authorize", s.page(s.authorize))
	mux.HandleFunc("POST /api/account/token", s.handle(s.token))
	mux.HandleFunc("POST /api/account/token/revoke", s.handle(s.revoke))
	mux.HandleFunc("GET /api/account/me", s.client(s.me))
	mux.HandleFunc("POST /api/account/delete", s.handle(s.deleteAccount))
}

// registrationCode is what somebody needs to make an account here. It is made at
// the first start and kept with the data.
func (s *Site) registrationCode() string {
	var code string
	if !s.one("SELECT value FROM meta WHERE name = 'registration-code'", nil, &code) {
		raw := strings.ToUpper(strings.NewReplacer("-", "X", "_", "Y").Replace(random(9)))
		code = raw[:4] + "-" + raw[4:8] + "-" + raw[8:12]
		s.exec("INSERT INTO meta (name, value) VALUES ('registration-code', ?)", code)
	}
	return code
}
