// Package identity implements the device identity and device record defined in
// docs/protocols/identity.md. Every client platform must produce byte-identical
// encodings; the test vectors in docs/protocols/vectors pin them.
package identity

import (
	"bytes"
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/base32"
	"encoding/binary"
	"errors"
	"net/url"
	"regexp"
	"strings"
	"unicode"
	"unicode/utf8"
)

const (
	RecordVersion = 1

	MaxNameBytes  = 128
	MaxRelayBytes = 512
	// Seq is stored in signed 64-bit columns on some backends.
	MaxSeq = 1<<63 - 1

	// Each signature use has its own prefix so a signature made for one purpose
	// can never be replayed for another.
	recordSigPrefix = "xsime-device-record-v1\x00"
	loginSigPrefix  = "xsime-login-v1\x00"

	fixedLen = 1 + ed25519.PublicKeySize + 32 + 8
)

var platforms = map[string]bool{
	"macos": true, "ios": true, "android": true, "windows": true, "linux": true,
}

var (
	ErrMalformed    = errors.New("identity: malformed device record")
	ErrBadSignature = errors.New("identity: bad signature")
)

var relayShape = regexp.MustCompile(`^(https|wss)://([A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*|\[[0-9A-Fa-f:.]+\])(:[1-9][0-9]{0,4})?(/[A-Za-z0-9._~!$&'()*+,;=:@/%-]*)?(\?[A-Za-z0-9._~!$&'()*+,;=:@/?%-]*)?$`)

var idEncoding = base32.StdEncoding.WithPadding(base32.NoPadding)

// Record is a device's self-signed description of itself.
type Record struct {
	SignPub    ed25519.PublicKey // Ed25519, 32 bytes
	KexPub     [32]byte          // X25519
	Seq        uint64            // increases with every change; receivers reject lower values
	Platform   string
	Name       string
	InboxRelay string // empty, or an https:// or wss:// URL
}

// DeviceID is the first 16 bytes of SHA-256(signing public key), in lowercase
// unpadded base32 (26 characters).
func DeviceID(signPub ed25519.PublicKey) string {
	sum := sha256.Sum256(signPub)
	return strings.ToLower(idEncoding.EncodeToString(sum[:16]))
}

func (r *Record) DeviceID() string { return DeviceID(r.SignPub) }

func (r *Record) validate() error {
	if len(r.SignPub) != ed25519.PublicKeySize || r.Seq > MaxSeq || !platforms[r.Platform] {
		return ErrMalformed
	}
	if r.Name == "" || len(r.Name) > MaxNameBytes || !utf8.ValidString(r.Name) {
		return ErrMalformed
	}
	for _, c := range r.Name {
		if unicode.IsControl(c) {
			return ErrMalformed
		}
	}
	if r.InboxRelay != "" {
		if len(r.InboxRelay) > MaxRelayBytes {
			return ErrMalformed
		}
		// One shape, so that an address reads the same whatever parses it.
		u, err := url.Parse(r.InboxRelay)
		if err != nil || u.Host == "" || u.User != nil || len(u.Hostname()) > 253 || !relayShape.MatchString(r.InboxRelay) {
			return ErrMalformed
		}
	}
	return nil
}

func appendString(b []byte, s string) []byte {
	b = binary.BigEndian.AppendUint16(b, uint16(len(s)))
	return append(b, s...)
}

// Encode returns the canonical encoding, without the signature.
func (r *Record) Encode() ([]byte, error) {
	if err := r.validate(); err != nil {
		return nil, err
	}
	b := make([]byte, 0, fixedLen+6+len(r.Platform)+len(r.Name)+len(r.InboxRelay))
	b = append(b, RecordVersion)
	b = append(b, r.SignPub...)
	b = append(b, r.KexPub[:]...)
	b = binary.BigEndian.AppendUint64(b, r.Seq)
	b = appendString(b, r.Platform)
	b = appendString(b, r.Name)
	b = appendString(b, r.InboxRelay)
	return b, nil
}

// Sign returns the signed record: canonical encoding followed by the signature.
func (r *Record) Sign(priv ed25519.PrivateKey) ([]byte, error) {
	if !bytes.Equal(priv.Public().(ed25519.PublicKey), r.SignPub) {
		return nil, ErrMalformed
	}
	enc, err := r.Encode()
	if err != nil {
		return nil, err
	}
	sig := ed25519.Sign(priv, append([]byte(recordSigPrefix), enc...))
	return append(enc, sig...), nil
}

func readString(b []byte) (string, []byte, bool) {
	if len(b) < 2 {
		return "", nil, false
	}
	n := int(binary.BigEndian.Uint16(b))
	if len(b) < 2+n {
		return "", nil, false
	}
	return string(b[2 : 2+n]), b[2+n:], true
}

// ParseSigned decodes a signed record and verifies its self-signature. It
// rejects unknown versions, trailing bytes and any non-canonical field.
func ParseSigned(b []byte) (*Record, error) {
	if len(b) < fixedLen+6+ed25519.SignatureSize || b[0] != RecordVersion {
		return nil, ErrMalformed
	}
	enc, sig := b[:len(b)-ed25519.SignatureSize], b[len(b)-ed25519.SignatureSize:]
	r := &Record{SignPub: ed25519.PublicKey(bytes.Clone(enc[1:33]))}
	copy(r.KexPub[:], enc[33:65])
	r.Seq = binary.BigEndian.Uint64(enc[65:73])
	rest := enc[73:]
	var ok bool
	if r.Platform, rest, ok = readString(rest); !ok {
		return nil, ErrMalformed
	}
	if r.Name, rest, ok = readString(rest); !ok {
		return nil, ErrMalformed
	}
	if r.InboxRelay, rest, ok = readString(rest); !ok || len(rest) != 0 {
		return nil, ErrMalformed
	}
	if err := r.validate(); err != nil {
		return nil, err
	}
	if !ed25519.Verify(r.SignPub, append([]byte(recordSigPrefix), enc...), sig) {
		return nil, ErrBadSignature
	}
	return r, nil
}

// LoginMessage is what a device signs to bind itself to an account. It commits
// to the server origin and the email so the signature is useless elsewhere.
func LoginMessage(origin, email string, challenge []byte) []byte {
	b := []byte(loginSigPrefix)
	b = appendString(b, origin)
	b = appendString(b, email)
	return append(b, challenge...)
}

func SignLogin(priv ed25519.PrivateKey, origin, email string, challenge []byte) []byte {
	return ed25519.Sign(priv, LoginMessage(origin, email, challenge))
}

func VerifyLogin(pub ed25519.PublicKey, origin, email string, challenge, sig []byte) bool {
	return len(sig) == ed25519.SignatureSize && ed25519.Verify(pub, LoginMessage(origin, email, challenge), sig)
}
