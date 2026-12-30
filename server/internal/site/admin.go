package site

import (
	"errors"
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

// RegistrationCode is what somebody needs to make an account while XSIME_REGISTRATION is "code".
func (s *Site) RegistrationCode() (code string, err error) {
	err = s.owner(func() { code = s.registrationCode() })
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
	err = s.owner(func() {
		var id int64
		if found = s.one("SELECT id FROM accounts WHERE email = ?", args(normalEmail(email)), &id); found {
			password = random(12)
			s.setPassword(id, password)
			s.endSignInsOf(id)
			s.exec("DELETE FROM visits WHERE account = ?", id)
		}
	})
	if err == nil && !found {
		err = errors.New("no account with this address")
	}
	return
}

// Backup writes a copy of the whole database to a new file. It is safe while the server runs.
func (s *Site) Backup(file string) error {
	return s.owner(func() { s.exec("VACUUM INTO ?", file) })
}
