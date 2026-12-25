package aigateway_test

import (
	"bytes"
	"context"
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/aigateway"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

type memUsage struct {
	mu sync.Mutex
	m  map[string]store.AIUsage
}

func (u *memUsage) AIUsage(_ context.Context, account, period string) (store.AIUsage, error) {
	u.mu.Lock()
	defer u.mu.Unlock()
	return u.m[account+"/"+period], nil
}

func (u *memUsage) AddAIUsage(_ context.Context, account, period string, in, out int64) error {
	u.mu.Lock()
	defer u.mu.Unlock()
	v := u.m[account+"/"+period]
	v.Requests++
	v.InputTokens += in
	v.OutputTokens += out
	u.m[account+"/"+period] = v
	return nil
}

type env struct {
	t        *testing.T
	gw       *httptest.Server
	usage    *memUsage
	now      time.Time
	upstream func(w http.ResponseWriter, r *http.Request, body map[string]any)
	seen     []map[string]any // request bodies the upstream received
	seenAuth string
}

const secret = "the quick brown secret prompt"

func newEnv(t *testing.T, mutate func(*aigateway.Options)) *env {
	t.Helper()
	e := &env{t: t, usage: &memUsage{m: map[string]store.AIUsage{}}, now: time.Date(2026, 12, 8, 10, 0, 0, 0, time.UTC)}
	up := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/v1/chat/completions" {
			t.Errorf("upstream path %q", r.URL.Path)
		}
		var body map[string]any
		json.NewDecoder(r.Body).Decode(&body)
		e.seen = append(e.seen, body)
		e.seenAuth = r.Header.Get("Authorization")
		e.upstream(w, r, body)
	}))
	opt := aigateway.Options{
		UpstreamURL: up.URL + "/v1/", UpstreamKey: "sk-upstream",
		Models:        []aigateway.Model{{ID: "fast", Upstream: "vendor-small"}, {ID: "smart", Upstream: "vendor-large"}},
		MonthlyTokens: 1000, MaxOutputTokens: 256, MaxRequestBytes: 4096,
		RequestsPerMinute: 5, Concurrency: 1, Timeout: 5 * time.Second,
	}
	if mutate != nil {
		mutate(&opt)
	}
	g := aigateway.New(e.usage, opt)
	g.SetClock(func() time.Time { return e.now })
	mux := http.NewServeMux()
	g.Routes(mux, func(w http.ResponseWriter, r *http.Request) (string, bool) {
		acct, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		if !ok {
			w.WriteHeader(401)
		}
		return acct, ok
	})
	e.gw = httptest.NewServer(mux)
	t.Cleanup(func() { e.gw.Close(); up.Close() })
	return e
}

func (e *env) do(method, path, account string, body any) (*http.Response, []byte) {
	e.t.Helper()
	var rd io.Reader
	if s, ok := body.(string); ok {
		rd = strings.NewReader(s)
	} else if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	}
	req, _ := http.NewRequest(method, e.gw.URL+path, rd)
	if account != "" {
		req.Header.Set("Authorization", "Bearer "+account)
	}
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		e.t.Fatal(err)
	}
	defer res.Body.Close()
	b, _ := io.ReadAll(res.Body)
	return res, b
}

func chatBody(extra map[string]any) map[string]any {
	b := map[string]any{"model": "fast", "messages": []map[string]string{{"role": "user", "content": secret}}}
	for k, v := range extra {
		b[k] = v
	}
	return b
}

func errCode(t *testing.T, b []byte) string {
	t.Helper()
	var v struct {
		Error struct{ Code, Type, Message string }
	}
	if err := json.Unmarshal(b, &v); err != nil || v.Error.Code == "" || v.Error.Message == "" || v.Error.Type == "" {
		t.Fatalf("not an error body: %s", b)
	}
	return v.Error.Code
}

func reply(w http.ResponseWriter, prompt, completion int) {
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(map[string]any{
		"id": "c1", "choices": []any{map[string]any{"message": map[string]string{"role": "assistant", "content": "hello"}}},
		"usage": map[string]int{"prompt_tokens": prompt, "completion_tokens": completion},
	})
}

func (e *env) used(account string) store.AIUsage {
	u, _ := e.usage.AIUsage(context.Background(), account, "2026-12")
	return u
}

func TestRequiresAccount(t *testing.T) {
	e := newEnv(t, nil)
	for _, p := range []string{"GET /v1/ai/models", "GET /v1/ai/usage", "POST /v1/ai/chat/completions"} {
		method, path, _ := strings.Cut(p, " ")
		if res, _ := e.do(method, path, "", chatBody(nil)); res.StatusCode != 401 {
			t.Errorf("%s: status %d", p, res.StatusCode)
		}
	}
	if len(e.seen) != 0 {
		t.Fatal("upstream was called without an account")
	}
}

func TestModels(t *testing.T) {
	e := newEnv(t, nil)
	res, b := e.do("GET", "/v1/ai/models", "a1", nil)
	if res.StatusCode != 200 || !bytes.Contains(b, []byte(`"id":"fast"`)) || !bytes.Contains(b, []byte(`"id":"smart"`)) ||
		bytes.Contains(b, []byte("vendor")) {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
}

func TestChatForwardsAndMeters(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 12, 30) }
	res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{
		"max_tokens": 99999, "temperature": 0.3, "user": "someone", "n": 4, "logit_bias": map[string]int{"1": 1},
		"thinking": map[string]string{"type": "disabled"}, "enable_thinking": false, "reasoning_effort": "low",
	}))
	if res.StatusCode != 200 || !bytes.Contains(b, []byte("hello")) {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
	got := e.seen[0]
	if got["model"] != "vendor-small" || got["max_tokens"] != float64(256) || got["temperature"] != 0.3 {
		t.Fatalf("forwarded %v", got)
	}
	if th, _ := got["thinking"].(map[string]any); th["type"] != "disabled" || got["enable_thinking"] != false ||
		got["reasoning_effort"] != "low" {
		t.Fatalf("thinking controls not forwarded: %v", got)
	}
	for _, k := range []string{"user", "n", "logit_bias", "stream_options"} {
		if _, ok := got[k]; ok {
			t.Errorf("forwarded %q", k)
		}
	}
	if e.seenAuth != "Bearer sk-upstream" {
		t.Fatalf("upstream auth %q", e.seenAuth)
	}
	if u := e.used("a1"); u != (store.AIUsage{Requests: 1, InputTokens: 12, OutputTokens: 30}) {
		t.Fatalf("usage %+v", u)
	}

	// No limit given: the cap is applied. A smaller limit is kept.
	e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
	e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{"max_completion_tokens": 40}))
	if e.seen[1]["max_tokens"] != float64(256) || e.seen[2]["max_completion_tokens"] != float64(40) {
		t.Fatalf("caps %v %v", e.seen[1], e.seen[2])
	}
	if _, ok := e.seen[2]["max_tokens"]; ok {
		t.Fatal("both limit fields sent")
	}

	res, b = e.do("GET", "/v1/ai/usage", "a1", nil)
	var u map[string]any
	json.Unmarshal(b, &u)
	if res.StatusCode != 200 || u["used_tokens"] != float64(126) || u["limit_tokens"] != float64(1000) ||
		u["period"] != "2026-12" || u["resets_at"] != float64(time.Date(2027, 1, 1, 0, 0, 0, 0, time.UTC).Unix()) {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
	if e.used("a2").Requests != 0 {
		t.Fatal("usage leaked across accounts")
	}
}

func sse(w http.ResponseWriter, events ...string) {
	w.Header().Set("Content-Type", "text/event-stream")
	for _, ev := range events {
		io.WriteString(w, "data: "+ev+"\n\n")
		w.(http.Flusher).Flush()
	}
}

const (
	deltaA    = `{"choices":[{"delta":{"content":"你好"}}]}`
	deltaB    = `{"choices":[{"delta":{"content":"世界"}}]}`
	usageOnly = `{"choices":[],"usage":{"prompt_tokens":7,"completion_tokens":9}}`
)

func TestStream(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		sse(w, deltaA, deltaB, usageOnly, "[DONE]")
	}
	res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{"stream": true}))
	want := "data: " + deltaA + "\n\ndata: " + deltaB + "\n\ndata: [DONE]\n\n"
	if res.StatusCode != 200 || string(b) != want || res.Header.Get("Content-Type") != "text/event-stream" {
		t.Fatalf("%d %q", res.StatusCode, b)
	}
	so, _ := e.seen[0]["stream_options"].(map[string]any)
	if so["include_usage"] != true {
		t.Fatalf("stream_options %v", e.seen[0]["stream_options"])
	}
	if u := e.used("a1"); u.InputTokens != 7 || u.OutputTokens != 9 {
		t.Fatalf("usage %+v", u)
	}

	// A client that asked for usage gets the usage event.
	_, b = e.do("POST", "/v1/ai/chat/completions", "a1",
		chatBody(map[string]any{"stream": true, "stream_options": map[string]bool{"include_usage": true}}))
	if !bytes.Contains(b, []byte(usageOnly)) {
		t.Fatalf("usage event dropped: %q", b)
	}
}

func TestStreamIsIncremental(t *testing.T) {
	e := newEnv(t, nil)
	gate := make(chan struct{})
	// Registered after newEnv's cleanup, so it runs first: a failure before the
	// gate opens must not leave the upstream handler blocking the servers' Close.
	var open sync.Once
	t.Cleanup(func() { open.Do(func() { close(gate) }) })
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		sse(w, deltaA)
		<-gate
		sse(w, "[DONE]")
	}
	b, _ := json.Marshal(chatBody(map[string]any{"stream": true}))
	req, _ := http.NewRequest("POST", e.gw.URL+"/v1/ai/chat/completions", bytes.NewReader(b))
	req.Header.Set("Authorization", "Bearer a1")
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer res.Body.Close()
	buf := make([]byte, len("data: "+deltaA+"\n\n"))
	done := make(chan error, 1)
	go func() { _, err := io.ReadFull(res.Body, buf); done <- err }()
	select {
	case err := <-done:
		if err != nil || !bytes.Contains(buf, []byte("你好")) {
			t.Fatalf("%v %q", err, buf)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("first event was not delivered before the upstream finished")
	}
	open.Do(func() { close(gate) })
	io.Copy(io.Discard, res.Body)
}

func TestEstimateWhenUpstreamReportsNoUsage(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { sse(w, deltaA, deltaB, "[DONE]") }
	e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{"stream": true}))
	if u := e.used("a1"); u.InputTokens < 5 || u.OutputTokens != 4 {
		t.Fatalf("usage %+v", u) // 12 bytes of reply ≈ 4 tokens
	}
}

func TestRejections(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 1, 1) }
	cases := []struct {
		body   any
		status int
		code   string
	}{
		{chatBody(map[string]any{"model": "vendor-large"}), 404, "model_not_found"},
		{map[string]any{"messages": []any{}}, 404, "model_not_found"},
		{map[string]any{"model": "fast"}, 400, "invalid_request"},
		{"not json", 400, "invalid_request"},
		{chatBody(map[string]any{"pad": strings.Repeat("x", 5000)}), 413, "request_too_large"},
	}
	for i, c := range cases {
		e.now = e.now.Add(time.Minute)
		res, b := e.do("POST", "/v1/ai/chat/completions", "a1", c.body)
		if res.StatusCode != c.status || errCode(t, b) != c.code {
			t.Errorf("case %d: %d %s", i, res.StatusCode, b)
		}
	}
	if len(e.seen) != 0 || e.used("a1").Requests != 0 {
		t.Fatal("a rejected request reached the upstream or was metered")
	}
}

func TestQuota(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 600, 500) }
	if res, _ := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil)); res.StatusCode != 200 {
		t.Fatal(res.StatusCode)
	}
	res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
	if res.StatusCode != 429 || errCode(t, b) != "quota_exceeded" || !bytes.Contains(b, []byte(`"resets_at"`)) {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
	if res, _ := e.do("POST", "/v1/ai/chat/completions", "a2", chatBody(nil)); res.StatusCode != 200 {
		t.Fatal("another account was blocked")
	}
	e.now = time.Date(2027, 1, 1, 0, 0, 1, 0, time.UTC)
	if res, _ := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil)); res.StatusCode != 200 {
		t.Fatal("quota did not reset in the new month")
	}
}

func TestRateAndConcurrency(t *testing.T) {
	e := newEnv(t, func(o *aigateway.Options) { o.MonthlyTokens = 0 })
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 1, 1) }
	for i := 0; i < 5; i++ {
		if res, _ := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil)); res.StatusCode != 200 {
			t.Fatal(i, res.StatusCode)
		}
	}
	res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
	if res.StatusCode != 429 || errCode(t, b) != "rate_limited" || res.Header.Get("Retry-After") == "" {
		t.Fatalf("%d %s", res.StatusCode, b)
	}

	e.now = e.now.Add(2 * time.Minute)
	entered, gate := make(chan struct{}), make(chan struct{})
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		entered <- struct{}{}
		<-gate
		reply(w, 1, 1)
	}
	first := make(chan int)
	go func() {
		res, _ := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
		first <- res.StatusCode
	}()
	<-entered
	res, b = e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
	if res.StatusCode != 429 || errCode(t, b) != "too_many_concurrent_requests" {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
	close(gate)
	if s := <-first; s != 200 {
		t.Fatal(s)
	}
	go func() { <-entered }()
	if res, _ := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil)); res.StatusCode != 200 {
		t.Fatal("slot was not released")
	}
}

func TestUpstreamErrors(t *testing.T) {
	e := newEnv(t, nil)
	const private = "org-operator-123 billing"
	status := 500
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		w.WriteHeader(status)
		json.NewEncoder(w).Encode(map[string]any{"error": map[string]string{"message": private}})
	}
	for _, c := range []struct {
		upstream, status int
		code             string
		relayed          bool
	}{{500, 502, "upstream_error", false}, {401, 502, "upstream_error", false}, {429, 503, "upstream_busy", false},
		{400, 400, "upstream_rejected", true}} {
		status = c.upstream
		res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(nil))
		if res.StatusCode != c.status || errCode(t, b) != c.code || bytes.Contains(b, []byte(private)) != c.relayed {
			t.Errorf("upstream %d: %d %s", c.upstream, res.StatusCode, b)
		}
	}
	if e.used("a1").Requests != 0 {
		t.Fatal("failed requests were metered")
	}
}

func TestLogsCarryNoContent(t *testing.T) {
	var logs bytes.Buffer
	old := slog.Default()
	slog.SetDefault(slog.New(slog.NewTextHandler(&logs, nil)))
	defer slog.SetDefault(old)

	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 3, 4) }
	e.do("POST", "/v1/ai/chat/completions", "acct-private", chatBody(nil))
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		w.WriteHeader(400)
		io.WriteString(w, `{"error":{"message":"bad: `+secret+`"}}`)
	}
	e.do("POST", "/v1/ai/chat/completions", "acct-private", chatBody(nil))

	out := logs.String()
	if !strings.Contains(out, "model=fast") || !strings.Contains(out, "output_tokens=4") {
		t.Fatalf("usage line missing: %s", out)
	}
	for _, s := range []string{secret, "hello", "acct-private", "sk-upstream"} {
		if strings.Contains(out, s) {
			t.Errorf("log contains %q: %s", s, out)
		}
	}
}

func TestExtraBodyWinsOverClient(t *testing.T) {
	e := newEnv(t, func(o *aigateway.Options) {
		o.ExtraBody = map[string]json.RawMessage{
			"thinking_budget": json.RawMessage(`256`), "temperature": json.RawMessage(`0.1`),
			// These three are the gateway's own and cannot be replaced.
			"model": json.RawMessage(`"other"`), "messages": json.RawMessage(`[]`), "stream": json.RawMessage(`true`),
		}
	})
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) { reply(w, 1, 1) }
	if res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{"temperature": 0.9})); res.StatusCode != 200 {
		t.Fatalf("%d %s", res.StatusCode, b)
	}
	got := e.seen[0]
	if got["thinking_budget"] != float64(256) || got["temperature"] != 0.1 || got["model"] != "vendor-small" ||
		got["stream"] != false || len(got["messages"].([]any)) != 1 {
		t.Fatalf("forwarded %v", got)
	}
}

// The server's general write timeout is shorter than a model reply. The
// gateway extends it per request; this runs it behind a server that has one.
func TestStreamOutlivesServerWriteTimeout(t *testing.T) {
	e := newEnv(t, nil)
	e.upstream = func(w http.ResponseWriter, _ *http.Request, _ map[string]any) {
		sse(w, deltaA)
		time.Sleep(1500 * time.Millisecond)
		sse(w, deltaB, "[DONE]")
	}
	e.gw.Close()
	e.gw = httptest.NewUnstartedServer(e.gw.Config.Handler)
	e.gw.Config.WriteTimeout = 500 * time.Millisecond
	e.gw.Start()
	e.now = time.Now() // deadlines are set on the real clock
	res, b := e.do("POST", "/v1/ai/chat/completions", "a1", chatBody(map[string]any{"stream": true}))
	if res.StatusCode != 200 || !bytes.Contains(b, []byte("世界")) || !bytes.Contains(b, []byte("[DONE]")) {
		t.Fatalf("stream cut short: %d %q", res.StatusCode, b)
	}
}

func TestParseModels(t *testing.T) {
	got, err := aigateway.ParseModels(" fast = vendor-small , smart ")
	if err != nil || len(got) != 2 || got[0] != (aigateway.Model{ID: "fast", Upstream: "vendor-small"}) ||
		got[1] != (aigateway.Model{ID: "smart", Upstream: "smart"}) {
		t.Fatalf("%v %v", got, err)
	}
	for _, bad := range []string{"", " , ", "a=,b", "a,a", "=x"} {
		if _, err := aigateway.ParseModels(bad); err == nil {
			t.Errorf("accepted %q", bad)
		}
	}
}
