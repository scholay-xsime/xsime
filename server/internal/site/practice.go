package site

import (
	"net/http"
	"time"
)

// The routes under /local play the owner for tests: the same ones the official
// service's practice site has, so the same tests drive both. They exist only with
// XSIME_PRACTICE=on, which the configuration allows on 127.0.0.1 alone.
func (s *Site) practiceRoutes(mux *http.ServeMux) {
	byEmail := func(next func(c *call, id int64) any) http.HandlerFunc {
		return s.handle(func(c *call) (any, *refusal) {
			var id int64
			if !s.one("SELECT id FROM accounts WHERE email = ?", args(normalEmail(c.text("email"))), &id) {
				return nil, refuse(http.StatusNotFound, "local_no_account", "No such account.")
			}
			return next(c, id), nil
		})
	}
	mux.HandleFunc("GET /local", s.handle(func(*call) (any, *refusal) {
		return map[string]any{"clients": []any{map[string]any{"id": clientID, "name": clientName, "redirectUris": []string{redirectURI}}},
			"registration": s.cfg.Registration, "ahead": int64(s.ahead / time.Second)}, nil
	}))
	// Here an account is a member until somebody says otherwise; `until: null` says so.
	mux.HandleFunc("POST /local/membership", byEmail(func(c *call, id int64) any {
		s.exec("UPDATE accounts SET member = ? WHERE id = ?", c.body["until"] != nil, id)
		return map[string]any{"member": c.body["until"] != nil}
	}))
	mux.HandleFunc("POST /local/sign-out", byEmail(func(_ *call, id int64) any {
		s.endSignInsOf(id)
		s.exec("UPDATE visits SET account = NULL WHERE account = ?", id)
		return map[string]any{"signedOut": true}
	}))
	mux.HandleFunc("POST /local/counts/clear", s.handle(func(*call) (any, *refusal) {
		s.limits.Reset()
		return map[string]any{"cleared": true}, nil
	}))
	// The clock runs that many seconds further ahead, and what has run out by then goes at once.
	mux.HandleFunc("POST /local/clock", s.handle(func(c *call) (any, *refusal) {
		seconds, ok := whole(c.body["advance"])
		if !ok {
			return nil, refuse(http.StatusBadRequest, "local_invalid", "advance: seconds.")
		}
		s.ahead += time.Duration(seconds) * time.Second
		s.tidy()
		return map[string]any{"ahead": int64(s.ahead / time.Second)}, nil
	}))
}
