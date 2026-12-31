package ratelimit

import (
	"strconv"
	"testing"
	"time"
)

func TestCounting(t *testing.T) {
	now := time.Unix(1_800_000_000, 0)
	l := New()
	l.Now = func() time.Time { return now }
	for n := 1; n <= 3; n++ {
		if !l.Allow("a", 3, time.Minute) {
			t.Fatalf("event %d refused", n)
		}
	}
	if l.Allow("a", 3, time.Minute) {
		t.Error("a fourth event within the minute")
	}
	if !l.Allow("b", 3, time.Minute) {
		t.Error("another key is counted apart")
	}
	now = now.Add(time.Minute)
	if !l.Allow("a", 3, time.Minute) {
		t.Error("after the minute")
	}
}

// Whoever makes keys faster than they run out does not make the server remember them all.
func TestMemoryIsBounded(t *testing.T) {
	now := time.Unix(1_800_000_000, 0)
	l := New()
	l.Now = func() time.Time { return now }
	l.Most = 100
	for n := 0; n < 10_000; n++ {
		l.Allow("stranger "+strconv.Itoa(n), 5, time.Hour)
		if l.Len() > l.Most {
			t.Fatalf("%d keys after %d callers", l.Len(), n+1)
		}
	}
	// Counts that have run out go first, and all of them.
	now = now.Add(2 * time.Hour)
	l.Allow("one more", 5, time.Hour)
	if l.Len() != 1 {
		t.Errorf("%d keys after everything ran out", l.Len())
	}
	// A key that is counted stays counted while there is room.
	for n := 0; n < 5; n++ {
		l.Allow("known", 5, time.Hour)
	}
	if l.Allow("known", 5, time.Hour) {
		t.Error("a sixth event")
	}
}
