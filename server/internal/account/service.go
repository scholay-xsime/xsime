// Package account implements email-code sign-in, sessions, device binding and
// account deletion.
package account

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base32"
	"encoding/base64"
	"errors"
	"fmt"
	"math/big"
	netmail "net/mail"
	"strings"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/identity"
	"github.com/scholay-xsime/xsime/server/internal/mail"
	"github.com/scholay-xsime/xsime/server/internal/ratelimit"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

const (
	purposeLogin  = "login"
	purposeDelete = "delete"

	codeTTL       = 10 * time.Minute
	maxAttempts   = 5
	accessTTL     = time.Hour
	refreshTTL    = 90 * 24 * time.Hour
	deletionGrace = 7 * 24 * time.Hour
	touchInterval = 5 * 60 // seconds
)

// apiError is an error that is safe to show to the client.
type apiError struct {
	Status  int
	Code    string
	Message string
}

func (e *apiError) Error() string { return e.Code }

var (
	errInvalidEmail  = &apiError{400, "invalid_email", "The email address is not valid."}
	errRateLimited   = &apiError{429, "rate_limited", "Too many requests. Try again later."}
	errMail          = &apiError{502, "mail_unavailable", "The verification email could not be sent."}
	errInvalidCode   = &apiError{400, "invalid_code", "The code is wrong or has expired."}
	errInvalidRecord = &apiError{400, "invalid_device_record", "The device record is not valid."}
	errInvalidSig    = &apiError{400, "invalid_signature", "The device signature is not valid."}
	errBoundElse     = &apiError{409, "device_bound_elsewhere", "This device is signed in to another account."}
	errStale         = &apiError{409, "stale_device_record", "The device record is older than the one on file."}
	errTooMany       = &apiError{409, "too_many_devices", "This account has reached its device limit."}
	errUnauthorized  = &apiError{401, "unauthorized", "Sign in again."}
	errNotFound      = &apiError{404, "not_found", "Not found."}
)

type Options struct {
	Origin     string
	Secret     []byte
	MaxDevices int
}

type Service struct {
	db      *store.DB
	mail    mail.Sender
	opt     Options
	limiter *ratelimit.Limiter
	now     func() time.Time
}

func New(db *store.DB, sender mail.Sender, opt Options) *Service {
	return &Service{db: db, mail: sender, opt: opt, limiter: ratelimit.New(), now: time.Now}
}

type Principal struct {
	AccountID string
	DeviceID  string
	SessionID string
}

var idEncoding = base32.StdEncoding.WithPadding(base32.NoPadding)

func randomBytes(n int) []byte {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		panic(err) // the OS random source failing is not recoverable
	}
	return b
}

func newID(prefix string) string {
	return prefix + strings.ToLower(idEncoding.EncodeToString(randomBytes(16)))
}

func newToken(prefix string) (token string, hash []byte) {
	token = prefix + base64.RawURLEncoding.EncodeToString(randomBytes(32))
	return token, hashToken(token)
}

func hashToken(token string) []byte {
	h := sha256.Sum256([]byte(token))
	return h[:]
}

func newCode() string {
	n, err := rand.Int(rand.Reader, big.NewInt(1_000_000))
	if err != nil {
		panic(err)
	}
	return fmt.Sprintf("%06d", n.Int64())
}

// codeHash keys the hash with the server secret: a six-digit code is too short
// to survive a plain hash if the database leaks.
func (s *Service) codeHash(id, code string) []byte {
	m := hmac.New(sha256.New, s.opt.Secret)
	m.Write([]byte("email-code\x00" + id + "\x00" + code))
	return m.Sum(nil)
}

func normalizeEmail(raw string) (string, error) {
	e := strings.ToLower(strings.TrimSpace(raw))
	a, err := netmail.ParseAddress(e)
	if err != nil || a.Address != e || len(e) > 254 || strings.ContainsAny(e, " \r\n") {
		return "", errInvalidEmail
	}
	return e, nil
}

type Challenge struct {
	ID        string
	Challenge []byte
	// Email is the normalised address. Clients sign this exact string.
	Email     string
	ExpiresIn int
}

// sendCode stores a fresh code and emails it. The record is removed again if
// the email cannot be sent.
func (s *Service) sendCode(ctx context.Context, email, purpose, accountID string) (Challenge, error) {
	now := s.now()
	c := store.EmailCode{
		ID:        newID("ch_"),
		Email:     email,
		Purpose:   purpose,
		AccountID: accountID,
		Challenge: randomBytes(32),
		ExpiresAt: now.Add(codeTTL).Unix(),
	}
	code := newCode()
	c.CodeHash = s.codeHash(c.ID, code)
	if err := s.db.CreateEmailCode(ctx, c); err != nil {
		return Challenge{}, err
	}
	subject, body := loginMail(code)
	if purpose == purposeDelete {
		subject, body = deleteMail(code)
	}
	if err := s.mail.Send(ctx, email, subject, body); err != nil {
		s.db.DeleteEmailCode(ctx, c.ID)
		return Challenge{}, fmt.Errorf("%w: %v", errMail, err)
	}
	return Challenge{ID: c.ID, Challenge: c.Challenge, Email: email, ExpiresIn: int(codeTTL.Seconds())}, nil
}

// StartLogin emails a sign-in code. Signing in and signing up are the same
// flow, so the response does not reveal whether the address has an account.
func (s *Service) StartLogin(ctx context.Context, rawEmail, ip string) (Challenge, error) {
	email, err := normalizeEmail(rawEmail)
	if err != nil {
		return Challenge{}, err
	}
	if !s.limiter.Allow("start-ip:"+ip, 30, time.Hour) ||
		!s.limiter.Allow("start-min:"+email, 1, time.Minute) ||
		!s.limiter.Allow("start-hour:"+email, 5, time.Hour) {
		return Challenge{}, errRateLimited
	}
	return s.sendCode(ctx, email, purposeLogin, "")
}

// checkCode validates and consumes an emailed code.
func (s *Service) checkCode(ctx context.Context, id, code, purpose string) (store.EmailCode, error) {
	c, err := s.db.GetEmailCode(ctx, id)
	if errors.Is(err, store.ErrNotFound) {
		return c, errInvalidCode
	}
	if err != nil {
		return c, err
	}
	if c.Purpose != purpose || c.Consumed || c.Attempts >= maxAttempts || c.ExpiresAt <= s.now().Unix() {
		return c, errInvalidCode
	}
	if !hmac.Equal(c.CodeHash, s.codeHash(id, code)) {
		if err := s.db.BumpCodeAttempts(ctx, id); err != nil {
			return c, err
		}
		return c, errInvalidCode
	}
	return c, nil
}

func (s *Service) consume(ctx context.Context, id string) error {
	ok, err := s.db.ConsumeEmailCode(ctx, id)
	if err != nil {
		return err
	}
	if !ok {
		return errInvalidCode
	}
	return nil
}

type Tokens struct {
	AccessToken      string
	AccessExpiresIn  int
	RefreshToken     string
	RefreshExpiresIn int
}

type LoginResult struct {
	AccountID            string
	DeviceID             string
	Tokens               Tokens
	DeletionPendingUntil int64
}

// CompleteLogin checks the emailed code and the device's proof of possession,
// then binds the device to the account and opens a session.
func (s *Service) CompleteLogin(ctx context.Context, challengeID, code string, signedRecord, signature []byte, ip string) (LoginResult, error) {
	var out LoginResult
	if !s.limiter.Allow("verify-ip:"+ip, 60, time.Hour) {
		return out, errRateLimited
	}
	c, err := s.checkCode(ctx, challengeID, code, purposeLogin)
	if err != nil {
		return out, err
	}
	rec, err := identity.ParseSigned(signedRecord)
	if err != nil {
		return out, errInvalidRecord
	}
	if !identity.VerifyLogin(rec.SignPub, s.opt.Origin, c.Email, c.Challenge, signature) {
		return out, errInvalidSig
	}
	if err := s.consume(ctx, challengeID); err != nil {
		return out, err
	}

	now := s.now()
	access, accessHash := newToken("xa_")
	refresh, refreshHash := newToken("xr_")
	acct, err := s.db.CompleteLogin(ctx, store.LoginParams{
		Email:        c.Email,
		NewAccountID: newID("acc_"),
		SessionID:    newID("ses_"),
		DeviceID:     rec.DeviceID(),
		Record:       signedRecord,
		Seq:          rec.Seq,
		Name:         rec.Name,
		Platform:     rec.Platform,
		AccessHash:   accessHash,
		RefreshHash:  refreshHash,
		AccessExp:    now.Add(accessTTL).Unix(),
		RefreshExp:   now.Add(refreshTTL).Unix(),
		Now:          now.Unix(),
		MaxDevices:   s.opt.MaxDevices,
	})
	switch {
	case errors.Is(err, store.ErrDeviceBoundElsewhere):
		return out, errBoundElse
	case errors.Is(err, store.ErrStaleRecord):
		return out, errStale
	case errors.Is(err, store.ErrTooManyDevices):
		return out, errTooMany
	case err != nil:
		return out, err
	}
	return LoginResult{
		AccountID:            acct.ID,
		DeviceID:             rec.DeviceID(),
		DeletionPendingUntil: acct.DeleteAfter,
		Tokens: Tokens{
			AccessToken: access, AccessExpiresIn: int(accessTTL.Seconds()),
			RefreshToken: refresh, RefreshExpiresIn: int(refreshTTL.Seconds()),
		},
	}, nil
}

// Refresh rotates both tokens. Reusing an old refresh token ends the session.
func (s *Service) Refresh(ctx context.Context, refreshToken string) (Tokens, error) {
	now := s.now()
	access, accessHash := newToken("xa_")
	refresh, refreshHash := newToken("xr_")
	_, err := s.db.RotateRefresh(ctx, hashToken(refreshToken), accessHash, refreshHash,
		now.Add(accessTTL).Unix(), now.Add(refreshTTL).Unix(), now.Unix())
	if errors.Is(err, store.ErrNotFound) || errors.Is(err, store.ErrRefreshReused) {
		return Tokens{}, errUnauthorized
	}
	if err != nil {
		return Tokens{}, err
	}
	return Tokens{
		AccessToken: access, AccessExpiresIn: int(accessTTL.Seconds()),
		RefreshToken: refresh, RefreshExpiresIn: int(refreshTTL.Seconds()),
	}, nil
}

// Authenticate resolves an access token. Revocation is immediate: tokens are
// opaque and looked up on every request.
func (s *Service) Authenticate(ctx context.Context, accessToken string) (Principal, error) {
	if !strings.HasPrefix(accessToken, "xa_") {
		return Principal{}, errUnauthorized
	}
	ses, err := s.db.SessionByAccessHash(ctx, hashToken(accessToken))
	now := s.now().Unix()
	if errors.Is(err, store.ErrNotFound) || (err == nil && ses.AccessExpires <= now) {
		return Principal{}, errUnauthorized
	}
	if err != nil {
		return Principal{}, err
	}
	if err := s.db.TouchDevice(ctx, ses.DeviceID, now, touchInterval); err != nil {
		return Principal{}, err
	}
	return Principal{AccountID: ses.AccountID, DeviceID: ses.DeviceID, SessionID: ses.ID}, nil
}

func (s *Service) Logout(ctx context.Context, p Principal) error {
	return s.db.DeleteSession(ctx, p.SessionID)
}

func (s *Service) LogoutAll(ctx context.Context, p Principal) error {
	return s.db.DeleteSessionsForAccount(ctx, p.AccountID)
}

func (s *Service) Account(ctx context.Context, p Principal) (store.Account, error) {
	return s.db.GetAccount(ctx, p.AccountID)
}

func (s *Service) Devices(ctx context.Context, p Principal) ([]store.Device, error) {
	return s.db.ListDevices(ctx, p.AccountID)
}

func (s *Service) RemoveDevice(ctx context.Context, p Principal, deviceID string) error {
	ok, err := s.db.RemoveDevice(ctx, p.AccountID, deviceID)
	if err != nil {
		return err
	}
	if !ok {
		return errNotFound
	}
	return nil
}

// StartDeletion emails a confirmation code to the account's address.
func (s *Service) StartDeletion(ctx context.Context, p Principal) (Challenge, error) {
	if !s.limiter.Allow("delete:"+p.AccountID, 3, time.Hour) {
		return Challenge{}, errRateLimited
	}
	acct, err := s.db.GetAccount(ctx, p.AccountID)
	if err != nil {
		return Challenge{}, err
	}
	return s.sendCode(ctx, acct.Email, purposeDelete, acct.ID)
}

// ConfirmDeletion schedules the account for deletion after the grace period
// and signs every device out. It returns when the deletion will happen.
func (s *Service) ConfirmDeletion(ctx context.Context, p Principal, challengeID, code string) (int64, error) {
	c, err := s.checkCode(ctx, challengeID, code, purposeDelete)
	if err != nil {
		return 0, err
	}
	if c.AccountID != p.AccountID {
		return 0, errInvalidCode
	}
	if err := s.consume(ctx, challengeID); err != nil {
		return 0, err
	}
	at := s.now().Add(deletionGrace).Unix()
	return at, s.db.ScheduleDeletion(ctx, p.AccountID, at)
}

func (s *Service) CancelDeletion(ctx context.Context, p Principal) error {
	return s.db.CancelDeletion(ctx, p.AccountID)
}

// Purge carries out due deletions and drops expired codes and sessions.
func (s *Service) Purge(ctx context.Context) (int64, error) {
	return s.db.Purge(ctx, s.now().Unix())
}

func loginMail(code string) (subject, body string) {
	return "犀术IME 登录验证码 / XSIME sign-in code", fmt.Sprintf(
		"您的登录验证码是：%[1]s\n\n10 分钟内有效，只能使用一次。如果不是您本人操作，请忽略这封邮件。\n\n"+
			"Your sign-in code is: %[1]s\n\nIt is valid for 10 minutes and works once. "+
			"If you did not request it, ignore this email.\n", code)
}

func deleteMail(code string) (subject, body string) {
	return "犀术IME 注销账号确认 / XSIME account deletion", fmt.Sprintf(
		"您正在申请注销账号，确认码是：%[1]s\n\n确认后所有设备会被退出，账号和云端数据将在 7 天后删除；"+
			"7 天内重新登录可以撤销。如果不是您本人操作，请忽略这封邮件，并检查邮箱是否安全。\n\n"+
			"You asked to delete your account. Your confirmation code is: %[1]s\n\n"+
			"After you confirm, every device is signed out and the account and its cloud data are deleted in 7 days. "+
			"Sign in again within 7 days to cancel. If this was not you, ignore this email and check that your mailbox is secure.\n", code)
}
