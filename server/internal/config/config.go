// Package config reads the server configuration from environment variables.
package config

import (
	"crypto/rand"
	"encoding/json"
	"errors"
	"fmt"
	netmail "net/mail"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

type Config struct {
	Listen     string
	Origin     string // public base URL, e.g. https://xsime.example
	DataDir    string
	Secret     []byte
	TrustProxy bool

	AccountEnabled bool
	MaxDevices     int

	MailMode     string // "smtp" or "log"
	SMTPHost     string
	SMTPPort     string
	SMTPUsername string
	SMTPPassword string
	SMTPFrom     netmail.Address
	SMTPImplicit bool

	AIEnabled         bool
	AIUpstreamURL     string
	AIUpstreamKey     string
	AIModels          string // parsed by the gateway
	AIMonthlyTokens   int64
	AIMaxOutputTokens int
	AIMaxRequestBytes int64
	AIRequestsPerMin  int
	AIConcurrency     int
	AITimeoutSeconds  int
	AIExtraBody       map[string]json.RawMessage
}

func env(key, def string) string {
	if v := strings.TrimSpace(os.Getenv(key)); v != "" {
		return v
	}
	return def
}

func envBool(key string, def bool) (bool, error) {
	v := os.Getenv(key)
	if v == "" {
		return def, nil
	}
	switch strings.ToLower(strings.TrimSpace(v)) {
	case "1", "true", "on", "yes":
		return true, nil
	case "0", "false", "off", "no":
		return false, nil
	}
	return def, fmt.Errorf("%s: expected on or off", key)
}

func Load() (*Config, error) {
	c := &Config{
		Listen:   env("XSIME_LISTEN", ":8080"),
		DataDir:  env("XSIME_DATA_DIR", "./data"),
		MailMode: env("XSIME_MAIL", "smtp"),
	}
	var err error
	if c.TrustProxy, err = envBool("XSIME_TRUST_PROXY", false); err != nil {
		return nil, err
	}
	if c.AccountEnabled, err = envBool("XSIME_ACCOUNT", true); err != nil {
		return nil, err
	}
	if c.MaxDevices, err = strconv.Atoi(env("XSIME_MAX_DEVICES", "10")); err != nil || c.MaxDevices < 1 {
		return nil, errors.New("XSIME_MAX_DEVICES: expected a positive number")
	}

	// The origin is signed by devices at login, so it must be exact and stable.
	c.Origin = strings.TrimRight(os.Getenv("XSIME_ORIGIN"), "/")
	u, err := url.Parse(c.Origin)
	if err != nil || u.Host == "" || u.Path != "" || u.RawQuery != "" || u.Fragment != "" || u.User != nil ||
		(u.Scheme != "https" && u.Scheme != "http") {
		return nil, errors.New("XSIME_ORIGIN: set the public address of this server, e.g. https://xsime.example")
	}

	if err := os.MkdirAll(c.DataDir, 0o700); err != nil {
		return nil, err
	}
	if c.Secret, err = loadSecret(c.DataDir); err != nil {
		return nil, err
	}

	if c.AIEnabled, err = envBool("XSIME_AI", false); err != nil {
		return nil, err
	}
	if c.AIEnabled {
		if !c.AccountEnabled {
			return nil, errors.New("XSIME_AI needs the account module: requests are metered per account")
		}
		c.AIUpstreamURL = strings.TrimRight(env("XSIME_AI_UPSTREAM_URL", ""), "/")
		up, err := url.Parse(c.AIUpstreamURL)
		if err != nil || up.Host == "" || (up.Scheme != "https" && up.Scheme != "http") || up.RawQuery != "" || up.User != nil {
			return nil, errors.New("XSIME_AI_UPSTREAM_URL: set the provider's OpenAI-compatible base URL, e.g. https://api.example.com/v1")
		}
		c.AIUpstreamKey = strings.TrimSpace(os.Getenv("XSIME_AI_UPSTREAM_KEY"))
		if c.AIModels = env("XSIME_AI_MODELS", ""); c.AIModels == "" {
			return nil, errors.New("XSIME_AI_MODELS: list the models to offer, e.g. fast=provider-model-name")
		}
		if raw := strings.TrimSpace(os.Getenv("XSIME_AI_EXTRA_BODY")); raw != "" {
			if err := json.Unmarshal([]byte(raw), &c.AIExtraBody); err != nil {
				return nil, errors.New("XSIME_AI_EXTRA_BODY: expected a JSON object of request fields, e.g. {\"thinking_budget\":1024}")
			}
		}
		var n int64
		for _, f := range []struct {
			key, def string
			min      int64
			set      func(int64)
		}{
			{"XSIME_AI_MONTHLY_TOKENS", "1000000", 0, func(v int64) { c.AIMonthlyTokens = v }},
			{"XSIME_AI_MAX_OUTPUT_TOKENS", "4096", 1, func(v int64) { c.AIMaxOutputTokens = int(v) }},
			{"XSIME_AI_MAX_REQUEST_KB", "256", 1, func(v int64) { c.AIMaxRequestBytes = v << 10 }},
			{"XSIME_AI_RPM", "20", 1, func(v int64) { c.AIRequestsPerMin = int(v) }},
			{"XSIME_AI_CONCURRENCY", "2", 1, func(v int64) { c.AIConcurrency = int(v) }},
			{"XSIME_AI_TIMEOUT_SECONDS", "300", 5, func(v int64) { c.AITimeoutSeconds = int(v) }},
		} {
			if n, err = strconv.ParseInt(env(f.key, f.def), 10, 32); err != nil || n < f.min {
				return nil, fmt.Errorf("%s: expected a number of at least %d", f.key, f.min)
			}
			f.set(n)
		}
	}

	if !c.AccountEnabled {
		return c, nil
	}
	switch c.MailMode {
	case "log":
	case "smtp":
		c.SMTPHost = env("XSIME_SMTP_HOST", "")
		c.SMTPPort = env("XSIME_SMTP_PORT", "465")
		c.SMTPUsername = env("XSIME_SMTP_USERNAME", "")
		c.SMTPPassword = os.Getenv("XSIME_SMTP_PASSWORD")
		from, err := netmail.ParseAddress(os.Getenv("XSIME_SMTP_FROM"))
		if c.SMTPHost == "" || err != nil {
			return nil, errors.New("account module needs XSIME_SMTP_HOST and XSIME_SMTP_FROM (or XSIME_MAIL=log for development)")
		}
		c.SMTPFrom = *from
		switch env("XSIME_SMTP_TLS", "") {
		case "":
			c.SMTPImplicit = c.SMTPPort == "465"
		case "implicit":
			c.SMTPImplicit = true
		case "starttls":
		default:
			return nil, errors.New("XSIME_SMTP_TLS: expected implicit or starttls")
		}
	default:
		return nil, errors.New("XSIME_MAIL: expected smtp or log")
	}
	return c, nil
}

// loadSecret returns XSIME_SECRET, or a key kept in the data directory that is
// generated on first start. It keys the hashes of emailed codes.
func loadSecret(dir string) ([]byte, error) {
	if v := os.Getenv("XSIME_SECRET"); v != "" {
		if len(v) < 32 {
			return nil, errors.New("XSIME_SECRET: must be at least 32 characters")
		}
		return []byte(v), nil
	}
	path := filepath.Join(dir, "secret.key")
	b, err := os.ReadFile(path)
	if err == nil {
		if len(b) < 32 {
			return nil, fmt.Errorf("%s: too short", path)
		}
		return b, nil
	}
	if !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	b = make([]byte, 32)
	if _, err := rand.Read(b); err != nil {
		return nil, err
	}
	return b, os.WriteFile(path, b, 0o600)
}
