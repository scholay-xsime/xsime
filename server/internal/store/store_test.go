package store

import (
	"context"
	"path/filepath"
	"testing"
)

func TestAIUsage(t *testing.T) {
	ctx := context.Background()
	db, err := Open(ctx, filepath.Join(t.TempDir(), "t.db"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	if _, err := db.sql.ExecContext(ctx, `INSERT INTO accounts (id, email, created_at) VALUES ('a1', 'a@example.com', 1)`); err != nil {
		t.Fatal(err)
	}
	if u, err := db.AIUsage(ctx, "a1", "2026-12"); err != nil || u != (AIUsage{}) {
		t.Fatalf("%+v %v", u, err)
	}
	for _, p := range []string{"2026-11", "2026-12", "2026-12"} {
		if err := db.AddAIUsage(ctx, "a1", p, 10, 5); err != nil {
			t.Fatal(err)
		}
	}
	if u, _ := db.AIUsage(ctx, "a1", "2026-12"); u != (AIUsage{Requests: 2, InputTokens: 20, OutputTokens: 10}) {
		t.Fatalf("%+v", u)
	}
	if err := db.PruneAIUsage(ctx, "2026-12"); err != nil {
		t.Fatal(err)
	}
	if u, _ := db.AIUsage(ctx, "a1", "2026-11"); u.Requests != 0 {
		t.Fatal("old period kept")
	}
	// Usage belongs to the account and goes with it.
	if err := db.AddAIUsage(ctx, "missing", "2026-12", 1, 1); err == nil {
		t.Fatal("usage recorded for an unknown account")
	}
	if _, err := db.sql.ExecContext(ctx, `DELETE FROM accounts WHERE id = 'a1'`); err != nil {
		t.Fatal(err)
	}
	if u, _ := db.AIUsage(ctx, "a1", "2026-12"); u.Requests != 0 {
		t.Fatal("usage outlived its account")
	}
}
