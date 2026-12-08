package identity

import (
	"bytes"
	"crypto/ed25519"
	"encoding/hex"
	"encoding/json"
	"os"
	"testing"
)

const vectorPath = "../../../docs/protocols/vectors/identity-v1.json"

type vector struct {
	Note          string `json:"note"`
	SignSeed      string `json:"sign_seed"`
	SignPub       string `json:"sign_pub"`
	KexPub        string `json:"kex_pub"`
	Seq           uint64 `json:"seq"`
	Platform      string `json:"platform"`
	Name          string `json:"name"`
	InboxRelay    string `json:"inbox_relay"`
	DeviceID      string `json:"device_id"`
	Encoding      string `json:"encoding"`
	SignedRecord  string `json:"signed_record"`
	LoginOrigin   string `json:"login_origin"`
	LoginEmail    string `json:"login_email"`
	LoginChalleng string `json:"login_challenge"`
	LoginMessage  string `json:"login_message"`
	LoginSig      string `json:"login_signature"`
}

func fixture() (ed25519.PrivateKey, *Record) {
	seed := make([]byte, ed25519.SeedSize)
	for i := range seed {
		seed[i] = byte(i)
	}
	priv := ed25519.NewKeyFromSeed(seed)
	r := &Record{
		SignPub:    priv.Public().(ed25519.PublicKey),
		Seq:        7,
		Platform:   "ios",
		Name:       "测试 iPhone",
		InboxRelay: "wss://relay.example/v1",
	}
	for i := range r.KexPub {
		r.KexPub[i] = byte(32 + i)
	}
	return priv, r
}

func TestRoundTrip(t *testing.T) {
	priv, r := fixture()
	signed, err := r.Sign(priv)
	if err != nil {
		t.Fatal(err)
	}
	got, err := ParseSigned(signed)
	if err != nil {
		t.Fatal(err)
	}
	if got.DeviceID() != r.DeviceID() || got.Name != r.Name || got.Seq != r.Seq ||
		got.Platform != r.Platform || got.InboxRelay != r.InboxRelay || got.KexPub != r.KexPub {
		t.Fatalf("round trip mismatch: %+v", got)
	}
	if len(r.DeviceID()) != 26 {
		t.Fatalf("device id length %d", len(r.DeviceID()))
	}
}

func TestRejects(t *testing.T) {
	priv, r := fixture()
	signed, _ := r.Sign(priv)

	for i := range signed {
		bad := bytes.Clone(signed)
		bad[i] ^= 1
		if _, err := ParseSigned(bad); err == nil {
			t.Fatalf("accepted record with byte %d flipped", i)
		}
	}
	if _, err := ParseSigned(append(bytes.Clone(signed), 0)); err == nil {
		t.Fatal("accepted trailing byte")
	}
	if _, err := ParseSigned(signed[:len(signed)-1]); err == nil {
		t.Fatal("accepted truncated record")
	}

	for name, mutate := range map[string]func(*Record){
		"platform": func(r *Record) { r.Platform = "beos" },
		"empty":    func(r *Record) { r.Name = "" },
		"control":  func(r *Record) { r.Name = "a\nb" },
		"relay":    func(r *Record) { r.InboxRelay = "http://relay.example" },
		"userinfo": func(r *Record) { r.InboxRelay = "https://u:p@relay.example" },
		"seq":      func(r *Record) { r.Seq = MaxSeq + 1 },
	} {
		_, c := fixture()
		mutate(c)
		if _, err := c.Sign(priv); err == nil {
			t.Fatalf("signed invalid record: %s", name)
		}
	}
}

func TestLoginSignature(t *testing.T) {
	priv, r := fixture()
	ch := bytes.Repeat([]byte{9}, 32)
	sig := SignLogin(priv, "https://a.example", "u@example.com", ch)
	if !VerifyLogin(r.SignPub, "https://a.example", "u@example.com", ch, sig) {
		t.Fatal("valid login signature rejected")
	}
	if VerifyLogin(r.SignPub, "https://b.example", "u@example.com", ch, sig) ||
		VerifyLogin(r.SignPub, "https://a.example", "v@example.com", ch, sig) ||
		VerifyLogin(r.SignPub, "https://a.example", "u@example.com", bytes.Repeat([]byte{8}, 32), sig) {
		t.Fatal("login signature accepted for different context")
	}
	// A record signature must not pass as a login signature.
	signed, _ := r.Sign(priv)
	if VerifyLogin(r.SignPub, "", "", signed[:len(signed)-64], signed[len(signed)-64:]) {
		t.Fatal("record signature accepted as login signature")
	}
}

// TestVector pins the canonical bytes. Run with UPDATE_VECTORS=1 to regenerate
// after an intentional, versioned format change.
func TestVector(t *testing.T) {
	priv, r := fixture()
	enc, _ := r.Encode()
	signed, _ := r.Sign(priv)
	ch := bytes.Repeat([]byte{0xAB}, 32)
	want := vector{
		Note:          "Ed25519 here is deterministic (RFC 8032). Implementations with randomized signing must check that these signatures verify, not that theirs are byte-identical.",
		SignSeed:      hex.EncodeToString(priv.Seed()),
		SignPub:       hex.EncodeToString(r.SignPub),
		KexPub:        hex.EncodeToString(r.KexPub[:]),
		Seq:           r.Seq,
		Platform:      r.Platform,
		Name:          r.Name,
		InboxRelay:    r.InboxRelay,
		DeviceID:      r.DeviceID(),
		Encoding:      hex.EncodeToString(enc),
		SignedRecord:  hex.EncodeToString(signed),
		LoginOrigin:   "https://xsime.example",
		LoginEmail:    "user@example.com",
		LoginChalleng: hex.EncodeToString(ch),
	}
	want.LoginMessage = hex.EncodeToString(LoginMessage(want.LoginOrigin, want.LoginEmail, ch))
	want.LoginSig = hex.EncodeToString(SignLogin(priv, want.LoginOrigin, want.LoginEmail, ch))

	if os.Getenv("UPDATE_VECTORS") == "1" {
		out, _ := json.MarshalIndent(want, "", "  ")
		if err := os.WriteFile(vectorPath, append(out, '\n'), 0o644); err != nil {
			t.Fatal(err)
		}
		return
	}
	raw, err := os.ReadFile(vectorPath)
	if err != nil {
		t.Fatal(err)
	}
	var got vector
	if err := json.Unmarshal(raw, &got); err != nil {
		t.Fatal(err)
	}
	if got != want {
		t.Fatalf("vector drift:\n got %+v\nwant %+v", got, want)
	}
}
