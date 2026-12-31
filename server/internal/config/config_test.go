package config

import (
	"path/filepath"
	"strings"
	"testing"
)

func load(t *testing.T, settings map[string]string) (*Config, error) {
	t.Helper()
	for _, name := range []string{"XSIME_LISTEN", "XSIME_ORIGIN", "XSIME_TRUST_PROXY", "XSIME_REGISTRATION", "XSIME_PRACTICE"} {
		t.Setenv(name, settings[name])
	}
	t.Setenv("XSIME_DATA_DIR", filepath.Join(t.TempDir(), "data"))
	return Load()
}

func TestDefaults(t *testing.T) {
	c, err := load(t, map[string]string{"XSIME_ORIGIN": "https://xsime.example/"})
	if err != nil {
		t.Fatal(err)
	}
	if c.Origin != "https://xsime.example" || c.Listen != ":8080" || c.Registration != "code" || c.TrustProxy || c.Practice {
		t.Errorf("%+v", c)
	}
}

// What would start a server that is not what its owner meant is refused at the start.
func TestWhatIsRefused(t *testing.T) {
	good := map[string]string{"XSIME_ORIGIN": "https://xsime.example"}
	for name, change := range map[string][2]string{
		"no address":                        {"XSIME_ORIGIN", ""},
		"an address with a path":            {"XSIME_ORIGIN", "https://xsime.example/ime"},
		"an address without a scheme":       {"XSIME_ORIGIN", "xsime.example"},
		"another scheme":                    {"XSIME_ORIGIN", "ftp://xsime.example"},
		"an address with a name in it":      {"XSIME_ORIGIN", "https://me@xsime.example"},
		"a registration nobody knows":       {"XSIME_REGISTRATION", "invite"},
		"a switch that is neither":          {"XSIME_TRUST_PROXY", "maybe"},
		"practice on every interface":       {"XSIME_PRACTICE", "on"},
		"practice with a switch misspelled": {"XSIME_PRACTICE", "enabled"},
	} {
		settings := map[string]string{}
		for k, v := range good {
			settings[k] = v
		}
		settings[change[0]] = change[1]
		if c, err := load(t, settings); err == nil {
			t.Errorf("%s: taken as %+v", name, c)
		} else if !strings.Contains(err.Error(), change[0]) {
			t.Errorf("%s: the refusal does not name %s: %v", name, change[0], err)
		}
	}
}

// The routes that play the owner exist on this machine's own address only.
func TestPractice(t *testing.T) {
	for listen, taken := range map[string]bool{"127.0.0.1:8080": true, "[::1]:8080": true, ":8080": false, "0.0.0.0:8080": false, "192.168.1.20:8080": false, "localhost:8080": false} {
		c, err := load(t, map[string]string{"XSIME_ORIGIN": "http://127.0.0.1:8080", "XSIME_PRACTICE": "on", "XSIME_LISTEN": listen})
		if (err == nil) != taken {
			t.Errorf("%s: %+v %v", listen, c, err)
		}
	}
}
