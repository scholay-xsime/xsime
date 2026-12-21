// Package aigateway is the built-in AI module: an OpenAI-compatible
// chat/completions endpoint for signed-in accounts that forwards to one
// upstream provider, meters tokens per account and enforces a monthly quota.
//
// It never stores or logs prompts or replies. Logs carry the model, token
// counts, status and duration only.
package aigateway

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/ratelimit"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

// BasePath is the OpenAI-compatible base URL, relative to the server origin.
const BasePath = "/v1/ai"

// Model maps a public model name to the upstream provider's name.
type Model struct {
	ID       string
	Upstream string
}

type Options struct {
	UpstreamURL       string // OpenAI-compatible base, e.g. https://api.example.com/v1
	UpstreamKey       string
	Models            []Model
	MonthlyTokens     int64 // input + output per account and calendar month (UTC); 0 = unlimited
	MaxOutputTokens   int
	MaxRequestBytes   int64
	RequestsPerMinute int
	Concurrency       int // requests in flight per account
	Timeout           time.Duration
	// ExtraBody is merged into every upstream request and wins over what the
	// client sent. It carries provider-specific cost controls, such as a cap
	// on thinking tokens, which max_tokens does not bound on every provider.
	ExtraBody map[string]json.RawMessage
}

// UsageStore is the part of the store the gateway needs.
type UsageStore interface {
	AIUsage(ctx context.Context, accountID, period string) (store.AIUsage, error)
	AddAIUsage(ctx context.Context, accountID, period string, input, output int64) error
}

// Auth resolves the account of a request. On failure it writes the response
// and returns false.
type Auth func(http.ResponseWriter, *http.Request) (accountID string, ok bool)

type Gateway struct {
	opt     Options
	db      UsageStore
	client  *http.Client
	limiter *ratelimit.Limiter
	now     func() time.Time

	mu       sync.Mutex
	inFlight map[string]int
}

func New(db UsageStore, opt Options) *Gateway {
	tr := http.DefaultTransport.(*http.Transport).Clone()
	tr.ResponseHeaderTimeout = 2 * time.Minute
	opt.UpstreamURL = strings.TrimRight(opt.UpstreamURL, "/")
	return &Gateway{
		opt: opt, db: db, limiter: ratelimit.New(), now: time.Now, inFlight: map[string]int{},
		client: &http.Client{
			Transport: tr,
			// The upstream key must not follow a redirect to another host.
			CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
		},
	}
}

func (g *Gateway) ModelIDs() []string {
	ids := make([]string, len(g.opt.Models))
	for i, m := range g.opt.Models {
		ids[i] = m.ID
	}
	return ids
}

// Period is the usage period of t, and the time the next one starts.
func Period(t time.Time) (period string, resets time.Time) {
	t = t.UTC()
	return t.Format("2006-01"), time.Date(t.Year(), t.Month()+1, 1, 0, 0, 0, 0, time.UTC)
}

type apiError struct {
	Status  int
	Code    string
	Type    string
	Message string
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

// Errors use the OpenAI shape, which is a superset of the account API's.
func writeError(w http.ResponseWriter, e apiError, extra map[string]any) {
	body := map[string]any{"code": e.Code, "type": e.Type, "message": e.Message}
	for k, v := range extra {
		body[k] = v
	}
	writeJSON(w, e.Status, map[string]any{"error": body})
}

func (g *Gateway) Routes(mux *http.ServeMux, auth Auth) {
	mux.HandleFunc("GET "+BasePath+"/models", func(w http.ResponseWriter, r *http.Request) {
		if _, ok := auth(w, r); !ok {
			return
		}
		data := make([]map[string]any, 0, len(g.opt.Models))
		for _, m := range g.opt.Models {
			data = append(data, map[string]any{"id": m.ID, "object": "model", "owned_by": "xsime"})
		}
		writeJSON(w, 200, map[string]any{"object": "list", "data": data})
	})

	mux.HandleFunc("GET "+BasePath+"/usage", func(w http.ResponseWriter, r *http.Request) {
		account, ok := auth(w, r)
		if !ok {
			return
		}
		period, resets := Period(g.now())
		u, err := g.db.AIUsage(r.Context(), account, period)
		if err != nil {
			slog.Error("ai usage read failed", "err", err)
			writeError(w, apiError{500, "internal", "server_error", "Something went wrong."}, nil)
			return
		}
		writeJSON(w, 200, map[string]any{
			"period": period, "resets_at": resets.Unix(), "requests": u.Requests,
			"input_tokens": u.InputTokens, "output_tokens": u.OutputTokens,
			"used_tokens": u.InputTokens + u.OutputTokens, "limit_tokens": g.opt.MonthlyTokens,
		})
	})

	mux.HandleFunc("POST "+BasePath+"/chat/completions", func(w http.ResponseWriter, r *http.Request) {
		account, ok := auth(w, r)
		if !ok {
			return
		}
		g.chat(w, r, account)
	})
}

func (g *Gateway) acquire(account string) bool {
	g.mu.Lock()
	defer g.mu.Unlock()
	if g.inFlight[account] >= g.opt.Concurrency {
		return false
	}
	g.inFlight[account]++
	return true
}

func (g *Gateway) release(account string) {
	g.mu.Lock()
	defer g.mu.Unlock()
	if g.inFlight[account]--; g.inFlight[account] <= 0 {
		delete(g.inFlight, account)
	}
}

// Request fields forwarded upstream. Anything else is dropped, so a client
// cannot reach provider features the operator did not plan to pay for.
var forwarded = []string{
	"messages", "stream", "temperature", "top_p", "stop", "presence_penalty", "frequency_penalty",
	"response_format", "seed", "tools", "tool_choice", "max_tokens", "max_completion_tokens",
	// How much the model thinks; providers spell it differently (DeepSeek and
	// GLM use thinking, Qwen enable_thinking, OpenAI reasoning_effort).
	"thinking", "enable_thinking", "reasoning_effort",
}

type usage struct {
	PromptTokens     int64 `json:"prompt_tokens"`
	CompletionTokens int64 `json:"completion_tokens"`
}

type meter struct {
	model     string
	input     int64
	output    int64
	reported  bool  // the upstream reported token counts
	outBytes  int64 // reply text seen, for the estimate when it did not
	inBytes   int64
	delivered bool // the upstream accepted the request
}

// Rough estimate used only when the upstream reports no usage: UTF-8 text runs
// at about three bytes per token for CJK and four for English.
func estimate(bytes int64) int64 { return (bytes + 2) / 3 }

func (g *Gateway) chat(w http.ResponseWriter, r *http.Request, account string) {
	start := g.now()
	m := &meter{}
	status := 0
	fail := func(e apiError, extra map[string]any) {
		status = e.Status
		writeError(w, e, extra)
	}
	defer func() {
		slog.Info("ai request", "model", m.model, "status", status, "input_tokens", m.input,
			"output_tokens", m.output, "estimated", m.delivered && !m.reported,
			"ms", g.now().Sub(start).Milliseconds())
	}()

	if !g.limiter.Allow(account, g.opt.RequestsPerMinute, time.Minute) {
		w.Header().Set("Retry-After", "60")
		fail(apiError{429, "rate_limited", "rate_limit_error", "Too many requests. Try again in a minute."}, nil)
		return
	}
	if !g.acquire(account) {
		w.Header().Set("Retry-After", "5")
		fail(apiError{429, "too_many_concurrent_requests", "rate_limit_error",
			"Another request from this account is still running."}, nil)
		return
	}
	defer g.release(account)

	period, resets := Period(start)
	if g.opt.MonthlyTokens > 0 {
		u, err := g.db.AIUsage(r.Context(), account, period)
		if err != nil {
			slog.Error("ai usage read failed", "err", err)
			fail(apiError{500, "internal", "server_error", "Something went wrong."}, nil)
			return
		}
		if u.InputTokens+u.OutputTokens >= g.opt.MonthlyTokens {
			fail(apiError{429, "quota_exceeded", "insufficient_quota",
				"This month's built-in AI allowance is used up. It resets at the start of next month; " +
					"you can also use your own AI provider."},
				map[string]any{"resets_at": resets.Unix()})
			return
		}
	}

	raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, g.opt.MaxRequestBytes))
	if err != nil {
		var tooBig *http.MaxBytesError
		if errors.As(err, &tooBig) {
			fail(apiError{413, "request_too_large", "invalid_request_error", "The request is too large."}, nil)
		} else {
			fail(apiError{400, "invalid_request", "invalid_request_error", "The request could not be read."}, nil)
		}
		return
	}
	var in map[string]json.RawMessage
	if json.Unmarshal(raw, &in) != nil || len(in["messages"]) == 0 {
		fail(apiError{400, "invalid_request", "invalid_request_error",
			"Expected a JSON object with model and messages."}, nil)
		return
	}
	var name string
	json.Unmarshal(in["model"], &name)
	var upstreamModel string
	for _, mm := range g.opt.Models {
		if mm.ID == name {
			upstreamModel = mm.Upstream
		}
	}
	if upstreamModel == "" {
		fail(apiError{404, "model_not_found", "invalid_request_error", "This model is not offered here."}, nil)
		return
	}
	m.model = name
	m.inBytes = int64(len(in["messages"]) + len(in["tools"]))

	out := map[string]any{"model": upstreamModel}
	for _, k := range forwarded {
		if v, ok := in[k]; ok {
			out[k] = v
		}
	}
	// Cap the reply length; keep whichever field the client used.
	capped := false
	for _, k := range []string{"max_tokens", "max_completion_tokens"} {
		if v, ok := in[k]; ok {
			var n int
			if json.Unmarshal(v, &n) != nil || n < 1 || n > g.opt.MaxOutputTokens {
				n = g.opt.MaxOutputTokens
			}
			out[k] = n
			capped = true
		}
	}
	if !capped {
		out["max_tokens"] = g.opt.MaxOutputTokens
	}
	for k, v := range g.opt.ExtraBody {
		out[k] = v
	}
	out["model"] = upstreamModel
	out["messages"] = in["messages"]
	var stream bool
	json.Unmarshal(in["stream"], &stream)
	out["stream"] = stream
	clientWantsUsage := false
	if stream {
		var so struct {
			IncludeUsage bool `json:"include_usage"`
		}
		json.Unmarshal(in["stream_options"], &so)
		clientWantsUsage = so.IncludeUsage
		out["stream_options"] = map[string]bool{"include_usage": true}
	}
	body, _ := json.Marshal(out)

	ctx, cancel := context.WithTimeout(r.Context(), g.opt.Timeout)
	defer cancel()
	rc := http.NewResponseController(w)
	// The server's general write timeout is too short for a model reply.
	// A connection deadline is wall-clock time, so it does not come from g.now.
	rc.SetWriteDeadline(time.Now().Add(g.opt.Timeout + 10*time.Second))

	req, _ := http.NewRequestWithContext(ctx, "POST", g.opt.UpstreamURL+"/chat/completions", bytes.NewReader(body))
	req.Header.Set("Content-Type", "application/json")
	if g.opt.UpstreamKey != "" {
		req.Header.Set("Authorization", "Bearer "+g.opt.UpstreamKey)
	}
	if stream {
		req.Header.Set("Accept", "text/event-stream")
	}
	resp, err := g.client.Do(req)
	if err != nil {
		if r.Context().Err() != nil {
			status = 499 // the client went away
			return
		}
		slog.Error("ai upstream unreachable", "timeout", errors.Is(err, context.DeadlineExceeded))
		fail(apiError{502, "upstream_error", "server_error", "The AI provider could not be reached."}, nil)
		return
	}
	defer resp.Body.Close()

	if resp.StatusCode != http.StatusOK {
		g.upstreamFailure(resp, fail)
		return
	}
	m.delivered = true
	status = 200
	defer func() {
		if !m.reported {
			m.input, m.output = estimate(m.inBytes), estimate(m.outBytes)
		}
		// Record even if the client has gone: the tokens were spent.
		rctx, rcancel := context.WithTimeout(context.WithoutCancel(r.Context()), 5*time.Second)
		defer rcancel()
		if err := g.db.AddAIUsage(rctx, account, period, m.input, m.output); err != nil {
			slog.Error("ai usage write failed", "err", err)
		}
	}()

	if stream {
		g.relayStream(w, rc, resp.Body, m, clientWantsUsage)
		return
	}
	reply, err := io.ReadAll(io.LimitReader(resp.Body, 8<<20))
	if err != nil {
		fail(apiError{502, "upstream_error", "server_error", "The AI provider's reply was cut short."}, nil)
		return
	}
	var parsed struct {
		Usage   *usage `json:"usage"`
		Choices []struct {
			Message struct {
				Content json.RawMessage `json:"content"`
			} `json:"message"`
		} `json:"choices"`
	}
	if json.Unmarshal(reply, &parsed) == nil {
		if parsed.Usage != nil {
			m.input, m.output, m.reported = parsed.Usage.PromptTokens, parsed.Usage.CompletionTokens, true
		}
		for _, c := range parsed.Choices {
			m.outBytes += int64(len(c.Message.Content))
		}
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.Write(reply)
}

// upstreamFailure maps an upstream error without relaying its body, which may
// name the operator's account. Only a request rejection's message is passed on.
func (g *Gateway) upstreamFailure(resp *http.Response, fail func(apiError, map[string]any)) {
	slog.Warn("ai upstream refused", "upstream_status", resp.StatusCode)
	switch resp.StatusCode {
	case 400, 413, 422:
		msg := "The AI provider rejected the request."
		var e struct {
			Error struct {
				Message string `json:"message"`
			} `json:"error"`
		}
		b, _ := io.ReadAll(io.LimitReader(resp.Body, 64<<10))
		if json.Unmarshal(b, &e) == nil && e.Error.Message != "" {
			msg = e.Error.Message
			if len(msg) > 500 {
				msg = strings.ToValidUTF8(msg[:500], "")
			}
		}
		fail(apiError{400, "upstream_rejected", "invalid_request_error", msg}, nil)
	case 429:
		fail(apiError{503, "upstream_busy", "server_error", "The AI provider is busy. Try again shortly."}, nil)
	default:
		fail(apiError{502, "upstream_error", "server_error", "The AI provider returned an error."}, nil)
	}
}

// relayStream copies server-sent events to the client as they arrive and reads
// token counts from them.
func (g *Gateway) relayStream(w http.ResponseWriter, rc *http.ResponseController, body io.Reader, m *meter, clientWantsUsage bool) {
	h := w.Header()
	h.Set("Content-Type", "text/event-stream")
	h.Set("Cache-Control", "no-store")
	h.Set("X-Accel-Buffering", "no")
	w.WriteHeader(200)
	rc.Flush()

	sc := bufio.NewScanner(body)
	sc.Buffer(make([]byte, 64<<10), 1<<20)
	skipBlank := false
	for sc.Scan() {
		line := sc.Bytes()
		if len(line) == 0 {
			if skipBlank {
				skipBlank = false
				continue
			}
			if _, err := w.Write([]byte("\n")); err != nil {
				return
			}
			rc.Flush()
			continue
		}
		skipBlank = false
		if data, ok := bytes.CutPrefix(line, []byte("data:")); ok {
			data = bytes.TrimSpace(data)
			var chunk struct {
				Usage   *usage `json:"usage"`
				Choices []struct {
					Delta struct {
						Content   string `json:"content"`
						Reasoning string `json:"reasoning_content"`
					} `json:"delta"`
				} `json:"choices"`
			}
			if !bytes.Equal(data, []byte("[DONE]")) && json.Unmarshal(data, &chunk) == nil {
				for _, c := range chunk.Choices {
					m.outBytes += int64(len(c.Delta.Content) + len(c.Delta.Reasoning))
				}
				if chunk.Usage != nil {
					m.input, m.output, m.reported = chunk.Usage.PromptTokens, chunk.Usage.CompletionTokens, true
					// The gateway asked for this chunk; a client that did not
					// may not expect an event without choices.
					if len(chunk.Choices) == 0 && !clientWantsUsage {
						skipBlank = true
						continue
					}
				}
			}
		}
		if _, err := w.Write(append(line, '\n')); err != nil {
			return
		}
	}
}

// ParseModels reads "name=upstream,name2" (a bare name maps to itself).
func ParseModels(s string) ([]Model, error) {
	var out []Model
	seen := map[string]bool{}
	for _, part := range strings.Split(s, ",") {
		part = strings.TrimSpace(part)
		if part == "" {
			continue
		}
		id, up, found := strings.Cut(part, "=")
		id, up = strings.TrimSpace(id), strings.TrimSpace(up)
		if !found {
			up = id
		}
		if id == "" || up == "" || seen[id] {
			return nil, errors.New("expected a comma-separated list of name or name=upstream-name, without repeats: " + strconv.Quote(part))
		}
		seen[id] = true
		out = append(out, Model{ID: id, Upstream: up})
	}
	if len(out) == 0 {
		return nil, errors.New("list at least one model")
	}
	return out, nil
}
