// Package site is the whole service: the accounts, the devices of an account, the
// envelopes they pass each other and the objects they keep in step. It answers the
// routes the apps call at the official service, under the same paths and with the
// same answers, so an app that is given this server's address needs nothing else.
//
// It is made for one person or one household. Every account may use everything;
// there is no membership to buy and no AI here (an app uses its user's own model
// key for that).
package site

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"database/sql"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"strings"
	"sync"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/config"
	"github.com/scholay-xsime/xsime/server/internal/ratelimit"
)

// Version is the server release; overridden at build time with -ldflags.
var Version = "0.2.0-dev"

const maxBody = 4 << 20

// Site holds everything. One lock guards the database: a household's server
// answers one request at a time and never has to think about two at once. The
// one slow thing, the arithmetic of a password, is done without the lock.
type Site struct {
	cfg    config.Config
	db     *sql.DB
	mu     sync.Mutex
	limits *ratelimit.Limiter
	hub    *hub
	// Whoever does the arithmetic of a password holds a place here: two at a time.
	hashers chan struct{}
	// How long a request waits for such a place before it is told to come back.
	patience time.Duration
	// What a page's CSRF value is made with. Read from the data at first use.
	pageSecret []byte
	secure     bool // the address is https, so cookies are Secure and named __Host-
	host       string
	// The clock runs ahead by this much. Only practice changes it.
	ahead time.Duration
}

func New(cfg config.Config, db *sql.DB) *Site {
	u, _ := url.Parse(cfg.Origin)
	return &Site{cfg: cfg, db: db, limits: ratelimit.New(), hub: newHub(), hashers: make(chan struct{}, 2), patience: 10 * time.Second,
		secure: u.Scheme == "https", host: u.Host}
}

func (s *Site) now() time.Time { return time.Now().Add(s.ahead) }
func (s *Site) nowMs() int64   { return s.now().UnixMilli() }

// refusal is an answer that says no: `{"error": {"code", "message", …}}`.
type refusal struct {
	status  int
	code    string
	message string
	extra   map[string]any
}

func refuse(status int, code, message string) *refusal {
	return &refusal{status: status, code: code, message: message}
}

func (r *refusal) with(name string, value any) *refusal {
	r.extra = map[string]any{name: value}
	return r
}

// call is one request as a route sees it.
type call struct {
	w    http.ResponseWriter
	r    *http.Request
	body map[string]any
	// Whoever asks: a client's sign-in, or a page's visit.
	signin *signin
	visit  *visit
	// What the first half of a route with a password found, for its second half.
	account int64
	salts   [][]byte
}

func (c *call) text(name string) string {
	v, _ := c.body[name].(string)
	return v
}

// whole reads a whole number that JSON may carry as a number.
func whole(v any) (int64, bool) {
	f, ok := v.(float64)
	if !ok || f != float64(int64(f)) || f < 0 || f > 1<<53 {
		return 0, false
	}
	return int64(f), true
}

type route func(c *call) (any, *refusal)

func writeJSON(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(value)
}

func writeRefusal(w http.ResponseWriter, r *refusal) {
	body := map[string]any{"code": r.code, "message": r.message}
	for name, value := range r.extra {
		body[name] = value
	}
	writeJSON(w, r.status, map[string]any{"error": body})
}

// failure is a database error on its way up to `handle`, which answers 500. The
// routes below read as what they decide; none of them can do anything about a
// disk that does not answer.
type failure struct{ err error }

func check(err error) {
	if err != nil {
		panic(failure{err})
	}
}

// received reads the body of a request. Nil when it could not be read, and said so.
func received(w http.ResponseWriter, r *http.Request) *call {
	c := &call{w: w, r: r, body: map[string]any{}}
	if r.Method == http.MethodPost {
		raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, maxBody))
		if err != nil {
			writeRefusal(w, refuse(http.StatusRequestEntityTooLarge, "request_too_large", "The request is too large."))
			return nil
		}
		if len(raw) > 0 && json.Unmarshal(raw, &c.body) != nil {
			writeRefusal(w, refuse(http.StatusBadRequest, "invalid_request", "The request is not JSON."))
			return nil
		}
	}
	return c
}

// reply writes what a route answered.
func reply(c *call, value any, no *refusal) {
	if no != nil {
		writeRefusal(c.w, no)
		return
	}
	status := http.StatusOK
	if c.r.Method == http.MethodPost {
		status = http.StatusCreated
	}
	writeJSON(c.w, status, value)
}

// handle reads the body, takes the lock, runs the route and writes its answer.
func (s *Site) handle(next route) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if c := received(w, r); c != nil {
			value, no := s.locked(func() (any, *refusal) { return next(c) })
			reply(c, value, no)
		}
	}
}

// hashing is one password to turn into its key with one salt.
type hashing struct {
	password string
	salt     []byte
}

// slow is a route with a password in it. Turning a password into its key takes
// a good part of a second, on purpose, and nobody may hold the lock for that:
// a few strangers sending passwords would keep every device waiting. So the
// route comes in two halves, each with the lock, and the arithmetic between
// them without it. `first` decides whether to do the arithmetic at all (who
// asks, how often) and names the passwords and salts; `then` gets the keys, and
// reads again whatever it compares them with, which may have changed meanwhile.
func (s *Site) slow(first func(c *call) ([]hashing, *refusal), then func(c *call, keys [][]byte) (any, *refusal)) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		c := received(w, r)
		if c == nil {
			return
		}
		var work []hashing
		_, no := s.locked(func() (any, *refusal) {
			var no *refusal
			work, no = first(c)
			return nil, no
		})
		var keys [][]byte
		if no == nil {
			keys, no = s.keys(r.Context(), work)
		}
		if no != nil {
			writeRefusal(w, no)
			return
		}
		value, no := s.locked(func() (any, *refusal) { return then(c, keys) })
		reply(c, value, no)
	}
}

// keys does the arithmetic, two requests at a time. One that has waited long
// enough for its turn, or whose asker has gone, is told to come back.
func (s *Site) keys(ctx context.Context, work []hashing) ([][]byte, *refusal) {
	wait := time.NewTimer(s.patience)
	defer wait.Stop()
	busy := refuse(http.StatusTooManyRequests, "account_rate_limited", "The server is busy. Try again in a moment.")
	select {
	case s.hashers <- struct{}{}:
	case <-ctx.Done():
		return nil, busy
	case <-wait.C:
		return nil, busy
	}
	defer func() { <-s.hashers }()
	keys := make([][]byte, len(work))
	for i, one := range work {
		keys[i] = passwordHash(one.password, one.salt)
	}
	return keys, nil
}

// locked runs work with the lock held and turns a database error into a refusal.
func (s *Site) locked(work func() (any, *refusal)) (answer any, no *refusal) {
	s.mu.Lock()
	defer s.mu.Unlock()
	defer func() {
		if v := recover(); v != nil {
			f, ok := v.(failure)
			if !ok {
				panic(v)
			}
			slog.Error("database", "err", f.err)
			answer, no = nil, refuse(http.StatusInternalServerError, "internal", "Something went wrong.")
		}
	}()
	return work()
}

// allow counts one event and says whether it is still within the limit.
func (s *Site) allow(key string, limit int, period time.Duration) bool {
	return s.limits.Allow(key, limit, period)
}

// address is where the caller comes from, as the limits count it. Behind a
// reverse proxy (XSIME_TRUST_PROXY) it is the last X-Forwarded-For entry, the one
// the proxy itself appended; anything before that is what the caller claimed.
// An IPv6 caller is its /64: one line at home has that many addresses to itself.
func (s *Site) address(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	if s.cfg.TrustProxy {
		parts := strings.Split(strings.Join(r.Header.Values("X-Forwarded-For"), ","), ",")
		if last := strings.TrimSpace(parts[len(parts)-1]); last != "" {
			// What is not an address is not taken from a header: the proxy's own is used.
			if _, err := netip.ParseAddr(last); err == nil {
				host = last
			}
		}
	}
	ip, err := netip.ParseAddr(host)
	if err != nil {
		return host
	}
	ip = ip.Unmap().WithZone("")
	if ip.Is4() {
		return ip.String()
	}
	network, _ := ip.Prefix(64)
	return network.String()
}

var b64 = base64.RawURLEncoding

func random(bytes int) string {
	b := make([]byte, bytes)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	return b64.EncodeToString(b)
}

func hashOf(token string) []byte {
	sum := sha256.Sum256([]byte(token))
	return sum[:]
}

// stamp writes a time the way every answer does: 2026-12-23T09:41:07.000Z.
func stamp(ms int64) string {
	return time.UnixMilli(ms).UTC().Format("2006-01-02T15:04:05.000Z")
}

func decode(text string) ([]byte, bool) {
	b, err := b64.DecodeString(text)
	return b, err == nil
}

// Handler is every route of the server.
func (s *Site) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, _ *http.Request) { w.Write([]byte("ok\n")) })
	s.pageRoutes(mux)
	s.accountRoutes(mux)
	s.deviceRoutes(mux)
	s.relayRoutes(mux)
	s.storageRoutes(mux)
	if s.cfg.Practice {
		s.practiceRoutes(mux)
	}
	// What this server does not have is said in the shape an app expects.
	mux.HandleFunc("/api/", func(w http.ResponseWriter, _ *http.Request) {
		writeRefusal(w, refuse(http.StatusNotFound, "not_found", "This server has no such route."))
	})
	return logging(mux)
}

type statusWriter struct {
	http.ResponseWriter
	status int
}

func (w *statusWriter) WriteHeader(code int) {
	w.status = code
	w.ResponseWriter.WriteHeader(code)
}

// Unwrap lets the event stream reach the connection's deadlines and its Flush.
func (w *statusWriter) Unwrap() http.ResponseWriter { return w.ResponseWriter }

// logging records method, path, status and duration. It never logs bodies,
// query strings, headers or addresses.
func logging(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w, status: 200}
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Referrer-Policy", "no-referrer")
		defer func() {
			if r.URL.Path != "/healthz" {
				slog.Info("request", "method", r.Method, "path", r.URL.Path, "status", sw.status, "ms", time.Since(start).Milliseconds())
			}
		}()
		next.ServeHTTP(sw, r)
	})
}

// Tidy deletes what has run out: envelopes, sign-ins, codes, visits and the marks
// of deleted objects. `Run` calls it every minute.
func (s *Site) Tidy() error {
	_, no := s.locked(func() (any, *refusal) {
		s.tidy()
		return nil, nil
	})
	if no != nil {
		return errors.New("tidying failed")
	}
	return nil
}

func (s *Site) Run(stop <-chan struct{}) {
	tick := time.NewTicker(time.Minute)
	defer tick.Stop()
	for {
		select {
		case <-stop:
			return
		case <-tick.C:
			if err := s.Tidy(); err != nil {
				slog.Error("tidy", "err", err)
			}
		}
	}
}
