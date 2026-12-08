// Package store is the SQLite persistence layer. All SQL lives here so a second
// backend can be added behind the same methods.
package store

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"strings"

	_ "modernc.org/sqlite"
)

var (
	ErrNotFound             = errors.New("store: not found")
	ErrDeviceBoundElsewhere = errors.New("store: device is bound to another account")
	ErrStaleRecord          = errors.New("store: device record is older than the stored one")
	ErrTooManyDevices       = errors.New("store: account has too many devices")
	ErrRefreshReused        = errors.New("store: refresh token was already used")
)

// One entry per schema version; each entry is a list of single statements.
var migrations = [][]string{
	{
		`CREATE TABLE accounts (
			id TEXT PRIMARY KEY,
			email TEXT NOT NULL UNIQUE,
			created_at INTEGER NOT NULL,
			delete_after INTEGER)`,
		`CREATE TABLE devices (
			device_id TEXT PRIMARY KEY,
			account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			record BLOB NOT NULL,
			seq INTEGER NOT NULL,
			name TEXT NOT NULL,
			platform TEXT NOT NULL,
			created_at INTEGER NOT NULL,
			last_seen_at INTEGER NOT NULL)`,
		`CREATE INDEX devices_account ON devices(account_id)`,
		`CREATE TABLE sessions (
			id TEXT PRIMARY KEY,
			account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			device_id TEXT NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
			access_hash BLOB NOT NULL UNIQUE,
			access_expires INTEGER NOT NULL,
			refresh_hash BLOB NOT NULL UNIQUE,
			refresh_expires INTEGER NOT NULL,
			prev_refresh_hash BLOB,
			created_at INTEGER NOT NULL)`,
		`CREATE INDEX sessions_account ON sessions(account_id)`,
		`CREATE INDEX sessions_prev ON sessions(prev_refresh_hash)`,
		`CREATE TABLE email_codes (
			id TEXT PRIMARY KEY,
			email TEXT NOT NULL,
			purpose TEXT NOT NULL,
			account_id TEXT,
			code_hash BLOB NOT NULL,
			challenge BLOB NOT NULL,
			expires_at INTEGER NOT NULL,
			attempts INTEGER NOT NULL DEFAULT 0,
			consumed INTEGER NOT NULL DEFAULT 0)`,
		`CREATE INDEX email_codes_expires ON email_codes(expires_at)`,
	},
	{
		// Token counts per account and calendar month (UTC). No request content.
		`CREATE TABLE ai_usage (
			account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			period TEXT NOT NULL,
			requests INTEGER NOT NULL DEFAULT 0,
			input_tokens INTEGER NOT NULL DEFAULT 0,
			output_tokens INTEGER NOT NULL DEFAULT 0,
			PRIMARY KEY (account_id, period)) WITHOUT ROWID`,
	},
}

type DB struct{ sql *sql.DB }

type Account struct {
	ID          string
	Email       string
	CreatedAt   int64
	DeleteAfter int64 // 0 when no deletion is scheduled
}

type Device struct {
	ID         string
	Name       string
	Platform   string
	CreatedAt  int64
	LastSeenAt int64
}

type Session struct {
	ID            string
	AccountID     string
	DeviceID      string
	AccessExpires int64
}

type EmailCode struct {
	ID        string
	Email     string
	Purpose   string
	AccountID string
	CodeHash  []byte
	Challenge []byte
	ExpiresAt int64
	Attempts  int
	Consumed  bool
}

// Open opens (creating if needed) the database at path and migrates it. Before
// migrating an existing database it writes a backup next to it.
func Open(ctx context.Context, path string) (*DB, error) {
	if strings.ContainsAny(path, "?#") {
		return nil, fmt.Errorf("store: unsupported character in database path")
	}
	_, statErr := os.Stat(path)
	db, err := sql.Open("sqlite", "file:"+path+
		"?_pragma=busy_timeout(5000)&_pragma=journal_mode(WAL)&_pragma=foreign_keys(1)")
	if err != nil {
		return nil, err
	}
	// One connection: writes never contend, and this load does not need more.
	db.SetMaxOpenConns(1)
	d := &DB{sql: db}
	if err := d.migrate(ctx, path, statErr == nil); err != nil {
		db.Close()
		return nil, err
	}
	return d, nil
}

func (d *DB) Close() error { return d.sql.Close() }

func (d *DB) migrate(ctx context.Context, path string, existed bool) error {
	var v int
	if err := d.sql.QueryRowContext(ctx, "PRAGMA user_version").Scan(&v); err != nil {
		return err
	}
	if v > len(migrations) {
		return fmt.Errorf("store: database schema v%d is newer than this server (v%d)", v, len(migrations))
	}
	if v == len(migrations) {
		return nil
	}
	if existed && v > 0 {
		backup := fmt.Sprintf("%s.bak-v%d", path, v)
		if _, err := os.Stat(backup); errors.Is(err, os.ErrNotExist) {
			if _, err := d.sql.ExecContext(ctx, "VACUUM INTO ?", backup); err != nil {
				return fmt.Errorf("store: backup before migration: %w", err)
			}
		}
	}
	for i := v; i < len(migrations); i++ {
		tx, err := d.sql.BeginTx(ctx, nil)
		if err != nil {
			return err
		}
		for _, stmt := range migrations[i] {
			if _, err := tx.ExecContext(ctx, stmt); err != nil {
				tx.Rollback()
				return fmt.Errorf("store: migration to v%d: %w", i+1, err)
			}
		}
		if _, err := tx.ExecContext(ctx, fmt.Sprintf("PRAGMA user_version = %d", i+1)); err != nil {
			tx.Rollback()
			return err
		}
		if err := tx.Commit(); err != nil {
			return err
		}
	}
	return nil
}

// ---- email codes ----

func (d *DB) CreateEmailCode(ctx context.Context, c EmailCode) error {
	_, err := d.sql.ExecContext(ctx,
		`INSERT INTO email_codes (id, email, purpose, account_id, code_hash, challenge, expires_at)
		 VALUES (?, ?, ?, ?, ?, ?, ?)`,
		c.ID, c.Email, c.Purpose, c.AccountID, c.CodeHash, c.Challenge, c.ExpiresAt)
	return err
}

func (d *DB) DeleteEmailCode(ctx context.Context, id string) error {
	_, err := d.sql.ExecContext(ctx, `DELETE FROM email_codes WHERE id = ?`, id)
	return err
}

func (d *DB) GetEmailCode(ctx context.Context, id string) (EmailCode, error) {
	c := EmailCode{ID: id}
	var acct sql.NullString
	err := d.sql.QueryRowContext(ctx,
		`SELECT email, purpose, account_id, code_hash, challenge, expires_at, attempts, consumed
		 FROM email_codes WHERE id = ?`, id).
		Scan(&c.Email, &c.Purpose, &acct, &c.CodeHash, &c.Challenge, &c.ExpiresAt, &c.Attempts, &c.Consumed)
	if errors.Is(err, sql.ErrNoRows) {
		return c, ErrNotFound
	}
	c.AccountID = acct.String
	return c, err
}

func (d *DB) BumpCodeAttempts(ctx context.Context, id string) error {
	_, err := d.sql.ExecContext(ctx, `UPDATE email_codes SET attempts = attempts + 1 WHERE id = ?`, id)
	return err
}

// ConsumeEmailCode marks the code used. It reports false if it was already used.
func (d *DB) ConsumeEmailCode(ctx context.Context, id string) (bool, error) {
	res, err := d.sql.ExecContext(ctx, `UPDATE email_codes SET consumed = 1 WHERE id = ? AND consumed = 0`, id)
	if err != nil {
		return false, err
	}
	n, err := res.RowsAffected()
	return n == 1, err
}

// ---- login ----

type LoginParams struct {
	Email        string
	NewAccountID string // used only if the email has no account yet
	SessionID    string
	DeviceID     string
	Record       []byte
	Seq          uint64
	Name         string
	Platform     string
	AccessHash   []byte
	RefreshHash  []byte
	AccessExp    int64
	RefreshExp   int64
	Now          int64
	MaxDevices   int
}

// CompleteLogin finds or creates the account, binds the device and replaces the
// device's session, atomically.
func (d *DB) CompleteLogin(ctx context.Context, p LoginParams) (Account, error) {
	var acct Account
	tx, err := d.sql.BeginTx(ctx, nil)
	if err != nil {
		return acct, err
	}
	defer tx.Rollback()

	acct, err = scanAccount(tx.QueryRowContext(ctx,
		`SELECT id, email, created_at, delete_after FROM accounts WHERE email = ?`, p.Email))
	if errors.Is(err, ErrNotFound) {
		acct = Account{ID: p.NewAccountID, Email: p.Email, CreatedAt: p.Now}
		_, err = tx.ExecContext(ctx, `INSERT INTO accounts (id, email, created_at) VALUES (?, ?, ?)`,
			acct.ID, acct.Email, acct.CreatedAt)
	}
	if err != nil {
		return acct, err
	}

	var owner string
	var seq uint64
	err = tx.QueryRowContext(ctx, `SELECT account_id, seq FROM devices WHERE device_id = ?`, p.DeviceID).
		Scan(&owner, &seq)
	switch {
	case errors.Is(err, sql.ErrNoRows):
		var n int
		if err = tx.QueryRowContext(ctx, `SELECT COUNT(*) FROM devices WHERE account_id = ?`, acct.ID).Scan(&n); err != nil {
			return acct, err
		}
		if n >= p.MaxDevices {
			return acct, ErrTooManyDevices
		}
		_, err = tx.ExecContext(ctx,
			`INSERT INTO devices (device_id, account_id, record, seq, name, platform, created_at, last_seen_at)
			 VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
			p.DeviceID, acct.ID, p.Record, p.Seq, p.Name, p.Platform, p.Now, p.Now)
	case err != nil:
		return acct, err
	case owner != acct.ID:
		return acct, ErrDeviceBoundElsewhere
	case p.Seq < seq:
		return acct, ErrStaleRecord
	default:
		_, err = tx.ExecContext(ctx,
			`UPDATE devices SET record = ?, seq = ?, name = ?, platform = ?, last_seen_at = ? WHERE device_id = ?`,
			p.Record, p.Seq, p.Name, p.Platform, p.Now, p.DeviceID)
	}
	if err != nil {
		return acct, err
	}

	if _, err = tx.ExecContext(ctx, `DELETE FROM sessions WHERE device_id = ?`, p.DeviceID); err != nil {
		return acct, err
	}
	if _, err = tx.ExecContext(ctx,
		`INSERT INTO sessions (id, account_id, device_id, access_hash, access_expires, refresh_hash, refresh_expires, created_at)
		 VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
		p.SessionID, acct.ID, p.DeviceID, p.AccessHash, p.AccessExp, p.RefreshHash, p.RefreshExp, p.Now); err != nil {
		return acct, err
	}
	return acct, tx.Commit()
}

type rowScanner interface{ Scan(dest ...any) error }

func scanAccount(row rowScanner) (Account, error) {
	var a Account
	var del sql.NullInt64
	err := row.Scan(&a.ID, &a.Email, &a.CreatedAt, &del)
	if errors.Is(err, sql.ErrNoRows) {
		return a, ErrNotFound
	}
	a.DeleteAfter = del.Int64
	return a, err
}

// ---- sessions ----

func (d *DB) SessionByAccessHash(ctx context.Context, hash []byte) (Session, error) {
	var s Session
	err := d.sql.QueryRowContext(ctx,
		`SELECT id, account_id, device_id, access_expires FROM sessions WHERE access_hash = ?`, hash).
		Scan(&s.ID, &s.AccountID, &s.DeviceID, &s.AccessExpires)
	if errors.Is(err, sql.ErrNoRows) {
		return s, ErrNotFound
	}
	return s, err
}

// RotateRefresh swaps a session's tokens. Presenting a refresh token that was
// already rotated away revokes the session and returns ErrRefreshReused.
func (d *DB) RotateRefresh(ctx context.Context, oldHash, accessHash, refreshHash []byte, accessExp, refreshExp, now int64) (Session, error) {
	var s Session
	tx, err := d.sql.BeginTx(ctx, nil)
	if err != nil {
		return s, err
	}
	defer tx.Rollback()

	var exp int64
	err = tx.QueryRowContext(ctx,
		`SELECT id, account_id, device_id, refresh_expires FROM sessions WHERE refresh_hash = ?`, oldHash).
		Scan(&s.ID, &s.AccountID, &s.DeviceID, &exp)
	if errors.Is(err, sql.ErrNoRows) {
		res, err := tx.ExecContext(ctx, `DELETE FROM sessions WHERE prev_refresh_hash = ?`, oldHash)
		if err != nil {
			return s, err
		}
		if n, _ := res.RowsAffected(); n > 0 {
			if err := tx.Commit(); err != nil {
				return s, err
			}
			return s, ErrRefreshReused
		}
		return s, ErrNotFound
	}
	if err != nil {
		return s, err
	}
	if exp <= now {
		if _, err := tx.ExecContext(ctx, `DELETE FROM sessions WHERE id = ?`, s.ID); err != nil {
			return s, err
		}
		if err := tx.Commit(); err != nil {
			return s, err
		}
		return s, ErrNotFound
	}
	if _, err = tx.ExecContext(ctx,
		`UPDATE sessions SET access_hash = ?, access_expires = ?, refresh_hash = ?, refresh_expires = ?, prev_refresh_hash = ?
		 WHERE id = ?`, accessHash, accessExp, refreshHash, refreshExp, oldHash, s.ID); err != nil {
		return s, err
	}
	s.AccessExpires = accessExp
	return s, tx.Commit()
}

func (d *DB) DeleteSession(ctx context.Context, id string) error {
	_, err := d.sql.ExecContext(ctx, `DELETE FROM sessions WHERE id = ?`, id)
	return err
}

func (d *DB) DeleteSessionsForAccount(ctx context.Context, accountID string) error {
	_, err := d.sql.ExecContext(ctx, `DELETE FROM sessions WHERE account_id = ?`, accountID)
	return err
}

// ---- accounts and devices ----

func (d *DB) GetAccount(ctx context.Context, id string) (Account, error) {
	return scanAccount(d.sql.QueryRowContext(ctx,
		`SELECT id, email, created_at, delete_after FROM accounts WHERE id = ?`, id))
}

// TouchDevice records activity, at most once per minInterval seconds.
func (d *DB) TouchDevice(ctx context.Context, id string, now, minInterval int64) error {
	_, err := d.sql.ExecContext(ctx,
		`UPDATE devices SET last_seen_at = ? WHERE device_id = ? AND last_seen_at < ?`, now, id, now-minInterval)
	return err
}

func (d *DB) ListDevices(ctx context.Context, accountID string) ([]Device, error) {
	rows, err := d.sql.QueryContext(ctx,
		`SELECT device_id, name, platform, created_at, last_seen_at FROM devices
		 WHERE account_id = ? ORDER BY created_at, device_id`, accountID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []Device{}
	for rows.Next() {
		var v Device
		if err := rows.Scan(&v.ID, &v.Name, &v.Platform, &v.CreatedAt, &v.LastSeenAt); err != nil {
			return nil, err
		}
		out = append(out, v)
	}
	return out, rows.Err()
}

// RemoveDevice unbinds a device and, by cascade, deletes its sessions.
func (d *DB) RemoveDevice(ctx context.Context, accountID, deviceID string) (bool, error) {
	res, err := d.sql.ExecContext(ctx,
		`DELETE FROM devices WHERE device_id = ? AND account_id = ?`, deviceID, accountID)
	if err != nil {
		return false, err
	}
	n, err := res.RowsAffected()
	return n == 1, err
}

// ScheduleDeletion marks the account for deletion and signs every device out.
func (d *DB) ScheduleDeletion(ctx context.Context, accountID string, at int64) error {
	tx, err := d.sql.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, `UPDATE accounts SET delete_after = ? WHERE id = ?`, at, accountID); err != nil {
		return err
	}
	if _, err := tx.ExecContext(ctx, `DELETE FROM sessions WHERE account_id = ?`, accountID); err != nil {
		return err
	}
	return tx.Commit()
}

func (d *DB) CancelDeletion(ctx context.Context, accountID string) error {
	_, err := d.sql.ExecContext(ctx, `UPDATE accounts SET delete_after = NULL WHERE id = ?`, accountID)
	return err
}

// Purge deletes accounts whose deletion is due, with everything they own, and
// drops expired codes and sessions. It returns how many accounts were deleted.
func (d *DB) Purge(ctx context.Context, now int64) (int64, error) {
	tx, err := d.sql.BeginTx(ctx, nil)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx,
		`DELETE FROM email_codes WHERE expires_at <= ? OR email IN
		 (SELECT email FROM accounts WHERE delete_after IS NOT NULL AND delete_after <= ?)`, now, now); err != nil {
		return 0, err
	}
	res, err := tx.ExecContext(ctx, `DELETE FROM accounts WHERE delete_after IS NOT NULL AND delete_after <= ?`, now)
	if err != nil {
		return 0, err
	}
	n, _ := res.RowsAffected()
	if _, err := tx.ExecContext(ctx, `DELETE FROM sessions WHERE refresh_expires <= ?`, now); err != nil {
		return 0, err
	}
	return n, tx.Commit()
}

// ---- AI usage ----

type AIUsage struct {
	Requests     int64
	InputTokens  int64
	OutputTokens int64
}

// AIUsage returns an account's usage in one period ("2006-01"); zero when none.
func (d *DB) AIUsage(ctx context.Context, accountID, period string) (AIUsage, error) {
	var u AIUsage
	err := d.sql.QueryRowContext(ctx,
		`SELECT requests, input_tokens, output_tokens FROM ai_usage WHERE account_id = ? AND period = ?`,
		accountID, period).Scan(&u.Requests, &u.InputTokens, &u.OutputTokens)
	if errors.Is(err, sql.ErrNoRows) {
		return AIUsage{}, nil
	}
	return u, err
}

// AddAIUsage records one finished request.
func (d *DB) AddAIUsage(ctx context.Context, accountID, period string, input, output int64) error {
	_, err := d.sql.ExecContext(ctx,
		`INSERT INTO ai_usage (account_id, period, requests, input_tokens, output_tokens) VALUES (?, ?, 1, ?, ?)
		 ON CONFLICT (account_id, period) DO UPDATE SET requests = requests + 1,
		 input_tokens = input_tokens + excluded.input_tokens, output_tokens = output_tokens + excluded.output_tokens`,
		accountID, period, input, output)
	return err
}

// PruneAIUsage drops usage rows for periods before the given one.
func (d *DB) PruneAIUsage(ctx context.Context, before string) error {
	_, err := d.sql.ExecContext(ctx, `DELETE FROM ai_usage WHERE period < ?`, before)
	return err
}
