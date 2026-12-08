// Package config reads the server configuration from environment variables.
package config

import (
	"crypto/rand"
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
