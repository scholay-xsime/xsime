package account

import (
	"encoding/base64"
	"encoding/json"
	"errors"
	"log/slog"
	"net/http"
	"strings"
)

const maxBody = 64 << 10

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

func writeError(w http.ResponseWriter, r *http.Request, err error) {
	var api *apiError
	if !errors.As(err, &api) {
		slog.Error("request failed", "path", r.URL.Path, "err", err)
		api = &apiError{500, "internal", "Something went wrong."}
	} else if api.Status >= 500 {
		slog.Error("request failed", "path", r.URL.Path, "err", err)
	}
	writeJSON(w, api.Status, map[string]any{"error": map[string]string{"code": api.Code, "message": api.Message}})
}

func readJSON(w http.ResponseWriter, r *http.Request, v any) error {
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBody)).Decode(v); err != nil {
		return &apiError{400, "invalid_request", "The request body is not valid JSON."}
	}
	return nil
}

func b64(s string) ([]byte, error) {
	b, err := base64.RawURLEncoding.DecodeString(strings.TrimRight(s, "="))
	if err != nil {
		return nil, &apiError{400, "invalid_request", "Expected base64url data."}
	}
	return b, nil
}

func tokensJSON(t Tokens) map[string]any {
	return map[string]any{
		"access_token": t.AccessToken, "access_expires_in": t.AccessExpiresIn,
		"refresh_token": t.RefreshToken, "refresh_expires_in": t.RefreshExpiresIn,
	}
}

func challengeJSON(c Challenge) map[string]any {
	return map[string]any{
		"challenge_id": c.ID,
		"challenge":    base64.RawURLEncoding.EncodeToString(c.Challenge),
		"email":        c.Email,
		"expires_in":   c.ExpiresIn,
	}
}

// AuthenticateRequest resolves the bearer token of a request. When it fails it
// writes the error response itself and returns false. Other modules use it to
// require a signed-in account.
func (s *Service) AuthenticateRequest(w http.ResponseWriter, r *http.Request) (Principal, bool) {
	token, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if !ok {
		writeError(w, r, errUnauthorized)
		return Principal{}, false
	}
	p, err := s.Authenticate(r.Context(), token)
	if err != nil {
		writeError(w, r, err)
		return Principal{}, false
	}
	return p, true
}

// Routes registers the account API. clientIP extracts the caller's address for
// rate limiting.
func (s *Service) Routes(mux *http.ServeMux, clientIP func(*http.Request) string) {
	authed := func(h func(http.ResponseWriter, *http.Request, Principal)) http.HandlerFunc {
		return func(w http.ResponseWriter, r *http.Request) {
			if p, ok := s.AuthenticateRequest(w, r); ok {
				h(w, r, p)
			}
		}
	}

	mux.HandleFunc("POST /v1/auth/email/start", func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Email string `json:"email"`
		}
		if err := readJSON(w, r, &in); err != nil {
			writeError(w, r, err)
			return
		}
		c, err := s.StartLogin(r.Context(), in.Email, clientIP(r))
		if err != nil {
			writeError(w, r, err)
			return
		}
		writeJSON(w, 200, challengeJSON(c))
	})

	mux.HandleFunc("POST /v1/auth/email/verify", func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			ChallengeID  string `json:"challenge_id"`
			Code         string `json:"code"`
			DeviceRecord string `json:"device_record"`
			Signature    string `json:"signature"`
		}
		if err := readJSON(w, r, &in); err != nil {
			writeError(w, r, err)
			return
		}
		rec, err := b64(in.DeviceRecord)
		if err != nil {
			writeError(w, r, err)
			return
		}
		sig, err := b64(in.Signature)
		if err != nil {
			writeError(w, r, err)
			return
		}
		res, err := s.CompleteLogin(r.Context(), in.ChallengeID, strings.TrimSpace(in.Code), rec, sig, clientIP(r))
		if err != nil {
			writeError(w, r, err)
			return
		}
		out := tokensJSON(res.Tokens)
		out["account_id"] = res.AccountID
		out["device_id"] = res.DeviceID
		if res.DeletionPendingUntil != 0 {
			out["deletion_pending_until"] = res.DeletionPendingUntil
		}
		writeJSON(w, 200, out)
	})

	mux.HandleFunc("POST /v1/auth/refresh", func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			RefreshToken string `json:"refresh_token"`
		}
		if err := readJSON(w, r, &in); err != nil {
			writeError(w, r, err)
			return
		}
		t, err := s.Refresh(r.Context(), in.RefreshToken)
		if err != nil {
			writeError(w, r, err)
			return
		}
		writeJSON(w, 200, tokensJSON(t))
	})

	done := func(w http.ResponseWriter, r *http.Request, err error) {
		if err != nil {
			writeError(w, r, err)
			return
		}
		w.WriteHeader(http.StatusNoContent)
	}

	mux.HandleFunc("POST /v1/auth/logout", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		done(w, r, s.Logout(r.Context(), p))
	}))

	mux.HandleFunc("POST /v1/auth/logout-all", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		done(w, r, s.LogoutAll(r.Context(), p))
	}))

	mux.HandleFunc("GET /v1/account", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		a, err := s.Account(r.Context(), p)
		if err != nil {
			writeError(w, r, err)
			return
		}
		out := map[string]any{"account_id": a.ID, "email": a.Email, "created_at": a.CreatedAt, "device_id": p.DeviceID}
		if a.DeleteAfter != 0 {
			out["deletion_pending_until"] = a.DeleteAfter
		}
		writeJSON(w, 200, out)
	}))

	mux.HandleFunc("GET /v1/devices", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		devs, err := s.Devices(r.Context(), p)
		if err != nil {
			writeError(w, r, err)
			return
		}
		list := make([]map[string]any, 0, len(devs))
		for _, d := range devs {
			list = append(list, map[string]any{
				"device_id": d.ID, "name": d.Name, "platform": d.Platform,
				"created_at": d.CreatedAt, "last_seen_at": d.LastSeenAt, "current": d.ID == p.DeviceID,
			})
		}
		writeJSON(w, 200, map[string]any{"devices": list})
	}))

	mux.HandleFunc("DELETE /v1/devices/{id}", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		done(w, r, s.RemoveDevice(r.Context(), p, r.PathValue("id")))
	}))

	mux.HandleFunc("POST /v1/account/delete/start", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		c, err := s.StartDeletion(r.Context(), p)
		if err != nil {
			writeError(w, r, err)
			return
		}
		out := challengeJSON(c)
		delete(out, "challenge") // nothing is signed for deletion
		delete(out, "email")
		writeJSON(w, 200, out)
	}))

	mux.HandleFunc("POST /v1/account/delete/confirm", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		var in struct {
			ChallengeID string `json:"challenge_id"`
			Code        string `json:"code"`
		}
		if err := readJSON(w, r, &in); err != nil {
			writeError(w, r, err)
			return
		}
		at, err := s.ConfirmDeletion(r.Context(), p, in.ChallengeID, strings.TrimSpace(in.Code))
		if err != nil {
			writeError(w, r, err)
			return
		}
		writeJSON(w, 200, map[string]any{"deletion_pending_until": at})
	}))

	mux.HandleFunc("POST /v1/account/delete/cancel", authed(func(w http.ResponseWriter, r *http.Request, p Principal) {
		done(w, r, s.CancelDeletion(r.Context(), p))
	}))
}
