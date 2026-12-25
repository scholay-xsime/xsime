package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/account"
	"github.com/scholay-xsime/xsime/server/internal/aigateway"
	"github.com/scholay-xsime/xsime/server/internal/config"
	"github.com/scholay-xsime/xsime/server/internal/mail"
	"github.com/scholay-xsime/xsime/server/internal/server"
	"github.com/scholay-xsime/xsime/server/internal/store"
)

func main() {
	log := slog.New(slog.NewTextHandler(os.Stderr, nil))
	slog.SetDefault(log)
	if err := run(log); err != nil {
		log.Error("fatal", "err", err)
		os.Exit(1)
	}
}

func run(log *slog.Logger) error {
	// The database and key file hold account data: owner-only.
	syscall.Umask(0o077)
	cfg, err := config.Load()
	if err != nil {
		return err
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()

	db, err := store.Open(ctx, filepath.Join(cfg.DataDir, "xsime.db"))
	if err != nil {
		return err
	}
	defer db.Close()

	opt := server.Options{Origin: cfg.Origin, TrustProxy: cfg.TrustProxy}
	if cfg.AccountEnabled {
		var sender mail.Sender
		if cfg.MailMode == "log" {
			log.Warn("XSIME_MAIL=log: verification codes are written to this log. Do not use in production.")
			sender = mail.LogSender{Log: log}
		} else {
			sender = &mail.SMTP{
				Host: cfg.SMTPHost, Port: cfg.SMTPPort, Username: cfg.SMTPUsername, Password: cfg.SMTPPassword,
				From: cfg.SMTPFrom, ImplicitTLS: cfg.SMTPImplicit,
			}
		}
		opt.Account = account.New(db, sender, account.Options{
			Origin: cfg.Origin, Secret: cfg.Secret, MaxDevices: cfg.MaxDevices,
		})
		go purgeLoop(ctx, log, opt.Account, db)
	}
	if cfg.AIEnabled {
		models, err := aigateway.ParseModels(cfg.AIModels)
		if err != nil {
			return fmt.Errorf("XSIME_AI_MODELS: %w", err)
		}
		opt.AI = aigateway.New(db, aigateway.Options{
			UpstreamURL: cfg.AIUpstreamURL, UpstreamKey: cfg.AIUpstreamKey, Models: models,
			MonthlyTokens: cfg.AIMonthlyTokens, MaxOutputTokens: cfg.AIMaxOutputTokens,
			MaxRequestBytes: cfg.AIMaxRequestBytes, RequestsPerMinute: cfg.AIRequestsPerMin,
			Concurrency: cfg.AIConcurrency, Timeout: time.Duration(cfg.AITimeoutSeconds) * time.Second,
			ExtraBody: cfg.AIExtraBody,
		})
	}

	srv := &http.Server{
		Addr:              cfg.Listen,
		Handler:           server.New(opt),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      60 * time.Second,
		IdleTimeout:       120 * time.Second,
		MaxHeaderBytes:    16 << 10,
	}
	errc := make(chan error, 1)
	go func() { errc <- srv.ListenAndServe() }()
	log.Info("listening", "addr", cfg.Listen, "origin", cfg.Origin, "version", server.Version,
		"account", cfg.AccountEnabled, "ai", cfg.AIEnabled)

	select {
	case err := <-errc:
		return err
	case <-ctx.Done():
	}
	shutdownCtx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	if err := srv.Shutdown(shutdownCtx); err != nil && !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	return nil
}

// purgeLoop carries out due account deletions and clears expired rows.
func purgeLoop(ctx context.Context, log *slog.Logger, a *account.Service, db *store.DB) {
	t := time.NewTicker(time.Hour)
	defer t.Stop()
	for {
		if n, err := a.Purge(ctx); err != nil {
			log.Error("purge failed", "err", err)
		} else if n > 0 {
			log.Info("accounts deleted", "count", n)
		}
		// Usage counts are kept for a year.
		if err := db.PruneAIUsage(ctx, time.Now().UTC().AddDate(-1, 0, 0).Format("2006-01")); err != nil {
			log.Error("usage prune failed", "err", err)
		}
		select {
		case <-ctx.Done():
			return
		case <-t.C:
		}
	}
}
