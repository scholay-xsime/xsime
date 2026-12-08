package server_test

import (
	"bytes"
	"context"
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"testing"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/account"
	"github.com/scholay-xsime/xsime/server/internal/aigateway"
	"github.com/scholay-xsime/xsime/server/internal/mail"
	"github.com/scholay-xsime/xsime/server/internal/server"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

func TestAIModuleDiscoveryAndAuth(t *testing.T) {
	db, err := store.Open(context.Background(), filepath.Join(t.TempDir(), "t.db"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	const origin = "https://xsime.test"
	acct := account.New(db, mail.LogSender{Log: slog.New(slog.NewTextHandler(io.Discard, nil))},
		account.Options{Origin: origin, Secret: bytes.Repeat([]byte{1}, 32), MaxDevices: 3})
	gw := aigateway.New(db, aigateway.Options{
		UpstreamURL: "http://127.0.0.1:1/v1", Models: []aigateway.Model{{ID: "fast", Upstream: "vendor-small"}},
		MaxOutputTokens: 16, MaxRequestBytes: 1024, RequestsPerMinute: 5, Concurrency: 1, Timeout: time.Second,
	})

	on := httptest.NewServer(server.New(server.Options{Origin: origin, Account: acct, AI: gw}))
	defer on.Close()
	off := httptest.NewServer(server.New(server.Options{Origin: origin, Account: acct}))
	defer off.Close()

	get := func(url, token string) (int, []byte) {
		req, _ := http.NewRequest("GET", url, nil)
		if token != "" {
			req.Header.Set("Authorization", "Bearer "+token)
		}
		res, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer res.Body.Close()
		b, _ := io.ReadAll(res.Body)
		return res.StatusCode, b
	}

	var d struct {
		Modules struct {
			AI struct {
				Enabled  bool     `json:"enabled"`
				BasePath string   `json:"base_path"`
				Models   []string `json:"models"`
			} `json:"ai"`
		} `json:"modules"`
	}
	_, b := get(on.URL+"/.well-known/xsime-server", "")
	if json.Unmarshal(b, &d); !d.Modules.AI.Enabled || d.Modules.AI.BasePath != "/v1/ai" ||
		len(d.Modules.AI.Models) != 1 || d.Modules.AI.Models[0] != "fast" || bytes.Contains(b, []byte("vendor")) {
		t.Fatalf("discovery: %s", b)
	}
	_, b = get(off.URL+"/.well-known/xsime-server", "")
	if json.Unmarshal(b, &d); d.Modules.AI.Enabled {
		t.Fatalf("discovery: %s", b)
	}

	// The gateway sits behind the account module's real token check.
	for _, token := range []string{"", "xa_not-a-real-token", "sk-upstream"} {
		if status, _ := get(on.URL+"/v1/ai/models", token); status != 401 {
			t.Errorf("token %q: status %d", token, status)
		}
	}
	if status, _ := get(off.URL+"/v1/ai/models", ""); status != 404 {
		t.Errorf("module off: status %d", status)
	}
}
