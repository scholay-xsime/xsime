package account

import "time"

// SetClock lets tests control time for both the service and its rate limiter.
func (s *Service) SetClock(now func() time.Time) {
	s.now = now
	s.limiter.Now = now
}
