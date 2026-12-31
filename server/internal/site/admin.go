package site

import (
	"errors"
	"os"
	"time"
)

// What the owner does from the command line, on the machine the server runs on.

type AccountLine struct {
	Email   string
	Created time.Time
	Devices int
}

func (s *Site) owner(work func()) error {
	_, no := s.locked(func() (any, *refusal) {
		work()
		return nil, nil
	})
	if no != nil {
		return errors.New("the database did not answer")
	}
	return nil
}

// RegistrationCode is what somebody needs to make an account while
// XSIME_REGISTRATION is "code". made says it did not exist until now.
func (s *Site) RegistrationCode() (code string, made bool, err error) {
	err = s.owner(func() { code, made = s.registrationCode() })
	return
}

// NewRegistrationCode replaces the code, for when it has gone further than it
// should. Accounts that exist stay; the old code makes no more.
func (s *Site) NewRegistrationCode() (code string, err error) {
	err = s.owner(func() { code = s.newRegistrationCode() })
	return
}

func (s *Site) Accounts() (list []AccountLine, err error) {
	err = s.owner(func() {
		s.each("SELECT email, created, (SELECT COUNT(*) FROM devices WHERE account = accounts.id) FROM accounts ORDER BY id", nil, func(scan func(...any)) {
			var line AccountLine
			var created int64
			scan(&line.Email, &created, &line.Devices)
			line.Created = time.UnixMilli(created)
			list = append(list, line)
		})
	})
	return
}

// ResetPassword gives an account a new password, for whoever forgot theirs, and
// signs its apps out. There is no mail here to send a reset link with.
func (s *Site) ResetPassword(email string) (password string, err error) {
	found := false
	// The arithmetic is done before the lock is taken, as everywhere.
	password = random(12)
	salt := newSalt()
	key := passwordHash(password, salt)
	err = s.owner(func() {
		var id int64
		if found = s.one("SELECT id FROM accounts WHERE email = ?", args(normalEmail(email)), &id); found {
			s.exec("UPDATE accounts SET salt = ?, password = ? WHERE id = ?", salt, key, id)
			s.endSignInsOf(id)
			s.exec("DELETE FROM visits WHERE account = ?", id)
		}
	})
	if err == nil && !found {
		password, err = "", errors.New("no account with this address")
	}
	return
}

// Backup writes a copy of the whole database to a new file. It is safe while the
// server runs. A file that is there already is left alone, and said to be there.
func (s *Site) Backup(file string) error {
	if _, err := os.Stat(file); err == nil {
		return errors.New(file + " is there already: give the copy a name of its own, such as one with the date")
	}
	return s.owner(func() { s.exec("VACUUM INTO ?", file) })
}
