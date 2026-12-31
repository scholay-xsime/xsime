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
	// Most is how many keys are remembered at once.
	Most int
}

func New() *Limiter { return &Limiter{m: map[string]*window{}, Now: time.Now, Most: 50_000} }

// Allow counts one event for key and reports whether it is within limit events
// per period.
func (l *Limiter) Allow(key string, limit int, period time.Duration) bool {
	now := l.Now()
	l.mu.Lock()
	defer l.mu.Unlock()
	w := l.m[key]
	if w == nil && len(l.m) >= l.Most {
		for k, w := range l.m {
			if !now.Before(w.end) {
				delete(l.m, k)
			}
		}
		// Still full of counts that run: somebody is making keys faster than they
		// run out. Memory stays bounded whatever they do, so a tenth goes, whichever
		// the map hands over first. Those callers start counting again, which is
		// the lesser harm.
		for k := range l.m {
			if len(l.m) <= l.Most-l.Most/10 {
				break
			}
			delete(l.m, k)
		}
	}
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

// Len is how many keys are remembered now.
func (l *Limiter) Len() int {
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.m)
}

// Reset forgets every count.
func (l *Limiter) Reset() {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.m = map[string]*window{}
}
