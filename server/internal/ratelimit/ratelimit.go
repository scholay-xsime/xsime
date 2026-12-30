// Package ratelimit is a small in-memory fixed-window limiter. State is lost on
// restart, which is acceptable for a single-process server.
package ratelimit

import (
	"sync"
	"time"
)

type window struct {
	end   time.Time
	count int
}

type Limiter struct {
	mu  sync.Mutex
	m   map[string]*window
	Now func() time.Time
}

func New() *Limiter { return &Limiter{m: map[string]*window{}, Now: time.Now} }

const sweepAt = 50_000

// Allow counts one event for key and reports whether it is within limit events
// per period.
func (l *Limiter) Allow(key string, limit int, period time.Duration) bool {
	now := l.Now()
	l.mu.Lock()
	defer l.mu.Unlock()
	if len(l.m) >= sweepAt {
		for k, w := range l.m {
			if !now.Before(w.end) {
				delete(l.m, k)
			}
		}
	}
	w := l.m[key]
	if w == nil || !now.Before(w.end) {
		w = &window{end: now.Add(period)}
		l.m[key] = w
	}
	if w.count >= limit {
		return false
	}
	w.count++
	return true
}

// Reset forgets every count.
func (l *Limiter) Reset() {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.m = map[string]*window{}
}
