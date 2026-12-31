package site

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"net/url"

	_ "modernc.org/sqlite"
)

// One entry per version of the layout; `user_version` says how many were applied.
var layouts = []string{`
CREATE TABLE meta (name TEXT PRIMARY KEY, value TEXT NOT NULL);

CREATE TABLE accounts (
	id INTEGER PRIMARY KEY AUTOINCREMENT,
	email TEXT NOT NULL UNIQUE,
	-- What devices are told as "the account": says nothing of the address or the number.
	tag TEXT NOT NULL UNIQUE,
	salt BLOB NOT NULL,
	password BLOB NOT NULL,
	member INTEGER NOT NULL DEFAULT 1,
	-- Storage: which emptying this is, the number of the last change, and the highest
	-- change number among the deletion marks that were cleared away.
	epoch INTEGER NOT NULL DEFAULT 1,
	change INTEGER NOT NULL DEFAULT 0,
	cleared INTEGER NOT NULL DEFAULT 0,
	created INTEGER NOT NULL);

-- A browser on the server's pages.
CREATE TABLE visits (
	token BLOB PRIMARY KEY,
	csrf TEXT NOT NULL,
	account INTEGER,
	expires INTEGER NOT NULL);

-- A code a page handed an app, to be traded for tokens once.
CREATE TABLE codes (
	code BLOB PRIMARY KEY,
	account INTEGER NOT NULL,
	challenge TEXT NOT NULL,
	expires INTEGER NOT NULL);

-- An app's sign-in. access is the one access token that is good now.
CREATE TABLE signins (
	id INTEGER PRIMARY KEY AUTOINCREMENT,
	account INTEGER NOT NULL,
	device_name TEXT NOT NULL,
	access BLOB NOT NULL,
	access_expires INTEGER NOT NULL,
	used INTEGER NOT NULL);
CREATE INDEX signins_account ON signins(account);

-- Every refresh token of a sign-in, with the access token given beside it.
-- parent is the token it was given for. spent is when it was used up.
CREATE TABLE refresh (
	token BLOB PRIMARY KEY,
	signin INTEGER NOT NULL,
	parent BLOB,
	access BLOB NOT NULL,
	confirmed INTEGER NOT NULL,
	spent INTEGER,
	expires INTEGER NOT NULL);
CREATE INDEX refresh_signin ON refresh(signin);
CREATE INDEX refresh_access ON refresh(access);
CREATE INDEX refresh_parent ON refresh(parent);

-- Refresh tokens of sign-ins that were ended because their device was removed,
-- so that the app can be told why.
CREATE TABLE ended (
	token BLOB PRIMARY KEY,
	reason TEXT NOT NULL,
	until INTEGER NOT NULL);

CREATE TABLE devices (
	account INTEGER NOT NULL,
	id TEXT NOT NULL,
	signin INTEGER NOT NULL,
	record BLOB NOT NULL,
	seq INTEGER NOT NULL,
	platform TEXT NOT NULL,
	name TEXT NOT NULL,
	registered INTEGER NOT NULL,
	seen INTEGER NOT NULL,
	PRIMARY KEY (account, id));
CREATE INDEX devices_signin ON devices(signin);

-- Devices the account removed: their keys do not register again.
CREATE TABLE removed (
	account INTEGER NOT NULL,
	id TEXT NOT NULL,
	at INTEGER NOT NULL,
	PRIMARY KEY (account, id));

CREATE TABLE envelopes (
	receipt INTEGER PRIMARY KEY AUTOINCREMENT,
	account INTEGER NOT NULL,
	recipient TEXT NOT NULL,
	sender TEXT NOT NULL,
	id TEXT NOT NULL,
	size INTEGER NOT NULL,
	sent INTEGER NOT NULL,
	expires INTEGER NOT NULL,
	bytes BLOB NOT NULL);
CREATE UNIQUE INDEX envelopes_number ON envelopes(account, sender, id);
CREATE INDEX envelopes_recipient ON envelopes(account, recipient, receipt);

CREATE TABLE objects (
	account INTEGER NOT NULL,
	collection TEXT NOT NULL,
	id TEXT NOT NULL,
	version INTEGER NOT NULL,
	change INTEGER NOT NULL,
	deleted INTEGER NOT NULL,
	size INTEGER NOT NULL,
	updated INTEGER NOT NULL,
	bytes BLOB,
	PRIMARY KEY (account, collection, id));
CREATE INDEX objects_change ON objects(account, change);
`}

// Open opens the database file, creating or upgrading its layout.
func Open(ctx context.Context, path string) (*sql.DB, error) {
	query := url.Values{}
	query.Add("_pragma", "journal_mode(WAL)")
	query.Add("_pragma", "busy_timeout(5000)")
	query.Add("_pragma", "synchronous(NORMAL)")
	db, err := sql.Open("sqlite", "file:"+path+"?"+query.Encode())
	if err != nil {
		return nil, err
	}
	// The site's lock lets one request in at a time; one connection is all it uses.
	db.SetMaxOpenConns(1)
	var version int
	if err := db.QueryRowContext(ctx, "PRAGMA user_version").Scan(&version); err != nil {
		db.Close()
		return nil, err
	}
	if version > len(layouts) {
		db.Close()
		return nil, errors.New("the data is from a newer version of this server")
	}
	for ; version < len(layouts); version++ {
		tx, err := db.BeginTx(ctx, nil)
		if err == nil {
			_, err = tx.ExecContext(ctx, layouts[version])
		}
		if err == nil {
			_, err = tx.ExecContext(ctx, fmt.Sprintf("PRAGMA user_version = %d", version+1))
		}
		if err == nil {
			err = tx.Commit()
		} else if tx != nil {
			tx.Rollback()
		}
		if err != nil {
			db.Close()
			return nil, err
		}
	}
	return db, nil
}

// exec runs a statement and says how many rows it changed.
func (s *Site) exec(query string, args ...any) int64 {
	result, err := s.db.Exec(query, args...)
	check(err)
	n, err := result.RowsAffected()
	check(err)
	return n
}

// insert runs an INSERT and returns the new row's number.
func (s *Site) insert(query string, args ...any) int64 {
	result, err := s.db.Exec(query, args...)
	check(err)
	id, err := result.LastInsertId()
	check(err)
	return id
}

// one reads a single row; false when there is none.
func (s *Site) one(query string, args []any, into ...any) bool {
	err := s.db.QueryRow(query, args...).Scan(into...)
	if errors.Is(err, sql.ErrNoRows) {
		return false
	}
	check(err)
	return true
}

// each calls row for every row of the answer. row scans it, and asks the database
// nothing else: there is one connection, and the answer is still on it.
func (s *Site) each(query string, args []any, row func(scan func(...any))) {
	rows, err := s.db.Query(query, args...)
	check(err)
	defer rows.Close()
	for rows.Next() {
		row(func(into ...any) { check(rows.Scan(into...)) })
	}
	check(rows.Err())
}

// atomically runs work in one transaction: all of it is kept, or none.
func (s *Site) atomically(work func()) {
	_, err := s.db.Exec("BEGIN IMMEDIATE")
	check(err)
	done := false
	defer func() {
		if !done {
			s.db.Exec("ROLLBACK")
		}
	}()
	work()
	_, err = s.db.Exec("COMMIT")
	check(err)
	done = true
}

func args(values ...any) []any { return values }

// tidy is called with the lock held.
func (s *Site) tidy() {
	now := s.nowMs()
	s.exec("DELETE FROM envelopes WHERE expires <= ?", now)
	s.exec("DELETE FROM codes WHERE expires <= ?", now)
	s.exec("DELETE FROM visits WHERE expires <= ?", now)
	s.exec("DELETE FROM ended WHERE until <= ?", now)
	// A sign-in none of whose refresh tokens is good any more has run out.
	var over []int64
	s.each("SELECT id FROM signins WHERE NOT EXISTS (SELECT 1 FROM refresh WHERE signin = signins.id AND expires > ?)", args(now), func(scan func(...any)) {
		var id int64
		scan(&id)
		over = append(over, id)
	})
	for _, id := range over {
		s.endSignIn(id, "signed_out", false)
	}
	// A refresh token that has run out is refused whether its row is there or not.
	// One that was used up stays until then: shown again, it says the token was copied.
	s.exec("DELETE FROM refresh WHERE expires <= ?", now)
	// Deletion marks are kept 90 days. Whoever stands before one that went has to
	// read everything again, so the account remembers how far the cleared ones reach.
	old := now - tombstoneDays*day
	s.exec(`UPDATE accounts SET cleared = MAX(cleared, COALESCE(
		(SELECT MAX(change) FROM objects WHERE account = accounts.id AND deleted = 1 AND updated <= ?), 0))`, old)
	s.exec("DELETE FROM objects WHERE deleted = 1 AND updated <= ?", old)
}
