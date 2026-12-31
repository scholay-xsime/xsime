// Package config reads the server configuration from environment variables.
package config

import (
	"errors"
	"fmt"
	"net"
	"net/url"
	"os"
	"strings"
)

type Config struct {
	Listen     string
	Origin     string // the address people enter in the app, e.g. https://xsime.example
	DataDir    string
	TrustProxy bool
	// Who may make an account: "code" (whoever has the registration code),
	// "open" (anybody who reaches the server) or "closed".
	Registration string
	// Practice adds the /local routes that tests play the owner with. Loopback only.
	Practice bool
}

func env(key, def string) string {
	if v := strings.TrimSpace(os.Getenv(key)); v != "" {
		return v
	}
	return def
}

func envBool(key string, def bool) (bool, error) {
	switch strings.ToLower(strings.TrimSpace(os.Getenv(key))) {
	case "":
		return def, nil
	case "1", "true", "on", "yes":
		return true, nil
	case "0", "false", "off", "no":
		return false, nil
	}
	return def, fmt.Errorf("%s: expected on or off", key)
}

func Load() (*Config, error) {
	c := &Config{
		Listen:       env("XSIME_LISTEN", ":8080"),
		DataDir:      env("XSIME_DATA_DIR", "./data"),
		Registration: env("XSIME_REGISTRATION", "code"),
	}
	var err error
	if c.TrustProxy, err = envBool("XSIME_TRUST_PROXY", false); err != nil {
		return nil, err
	}
	if c.Practice, err = envBool("XSIME_PRACTICE", false); err != nil {
		return nil, err
	}
	switch c.Registration {
	case "code", "open", "closed":
	default:
		return nil, errors.New("XSIME_REGISTRATION: expected code, open or closed")
	}

	// Pages compare it with the Origin header, and cookies are made for it.
	c.Origin = strings.TrimRight(os.Getenv("XSIME_ORIGIN"), "/")
	u, err := url.Parse(c.Origin)
	if err != nil || u.Host == "" || u.Path != "" || u.RawQuery != "" || u.Fragment != "" || u.User != nil ||
		(u.Scheme != "https" && u.Scheme != "http") {
		return nil, errors.New("XSIME_ORIGIN: set the address of this server as people enter it in the app, e.g. https://xsime.example")
	}
	if c.Practice {
		host, _, err := net.SplitHostPort(c.Listen)
		if ip := net.ParseIP(host); err != nil || ip == nil || !ip.IsLoopback() {
			return nil, errors.New("XSIME_PRACTICE: only with XSIME_LISTEN on 127.0.0.1")
		}
	}
	return c, os.MkdirAll(c.DataDir, 0o700)
}
