// Package server assembles the HTTP API from the enabled modules.
package server

import (
	"encoding/json"
	"log/slog"
	"net"
	"net/http"
	"strings"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/account"
	"github.com/scholay-xsime/xsime/server/internal/aigateway"
)

// Version is the server release; overridden at build time with -ldflags.
var Version = "0.1.0-dev"

const ProtocolVersion = 1

type Options struct {
	Origin     string
	TrustProxy bool
	Account    *account.Service   // nil when the account module is off
	AI         *aigateway.Gateway // nil when the AI module is off; needs Account
}

// ClientIP returns the caller's address. Behind a reverse proxy it takes the
// last X-Forwarded-For entry, which is the one the proxy itself appended.
func ClientIP(trustProxy bool) func(*http.Request) string {
	return func(r *http.Request) string {
		if trustProxy {
			if xff := r.Header.Get("X-Forwarded-For"); xff != "" {
				parts := strings.Split(xff, ",")
				if ip := strings.TrimSpace(parts[len(parts)-1]); ip != "" {
					return ip
				}
			}
		}
		host, _, err := net.SplitHostPort(r.RemoteAddr)
		if err != nil {
			return r.RemoteAddr
		}
		return host
	}
}

func New(opt Options) http.Handler {
	mux := http.NewServeMux()

	// Capability discovery: clients show only what this server provides.
	ai := map[string]any{"enabled": false}
	if opt.AI != nil && opt.Account != nil {
		// base_path is an OpenAI-compatible base URL relative to the origin.
		ai = map[string]any{"enabled": true, "base_path": aigateway.BasePath, "models": opt.AI.ModelIDs()}
	}
	discovery, _ := json.Marshal(map[string]any{
		"protocol": ProtocolVersion,
		"version":  Version,
		"origin":   opt.Origin,
		"modules": map[string]any{
			"account": map[string]any{"enabled": opt.Account != nil, "methods": []string{"email_code"}},
			"ai":      ai,
			"relay":   map[string]any{"enabled": false},
			"storage": map[string]any{"enabled": false},
			"push":    map[string]any{"enabled": false},
		},
	})
	mux.HandleFunc("GET /.well-known/xsime-server", func(w http.ResponseWriter, _ *http.Request) {
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
		w.Header().Set("Cache-Control", "max-age=300")
		w.Write(discovery)
	})
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, _ *http.Request) {
		w.Write([]byte("ok\n"))
	})

	if opt.Account != nil {
		opt.Account.Routes(mux, ClientIP(opt.TrustProxy))
		if opt.AI != nil {
			opt.AI.Routes(mux, func(w http.ResponseWriter, r *http.Request) (string, bool) {
				p, ok := opt.Account.AuthenticateRequest(w, r)
				return p.AccountID, ok
			})
		}
	}
	return logging(mux)
}

type statusWriter struct {
	http.ResponseWriter
	status int
}

// Unwrap lets http.ResponseController reach the connection for flushing and
// per-request deadlines.
func (w *statusWriter) Unwrap() http.ResponseWriter { return w.ResponseWriter }

func (w *statusWriter) WriteHeader(code int) {
	w.status = code
	w.ResponseWriter.WriteHeader(code)
}

// logging records method, path, status and duration. It never logs bodies,
// query strings, headers or addresses.
func logging(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w, status: 200}
		w.Header().Set("X-Content-Type-Options", "nosniff")
		defer func() {
			if v := recover(); v != nil {
				slog.Error("panic", "path", r.URL.Path, "panic", v)
				if sw.status == 200 {
					http.Error(sw, `{"error":{"code":"internal","message":"Something went wrong."}}`, 500)
				}
			}
			if r.URL.Path != "/healthz" {
				slog.Info("request", "method", r.Method, "path", r.URL.Path, "status", sw.status,
					"ms", time.Since(start).Milliseconds())
			}
		}()
		next.ServeHTTP(sw, r)
	})
}
