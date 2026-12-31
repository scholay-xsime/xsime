// xsime-server is a server of one's own for 犀术IME: accounts, sending text
// between one's devices, and keeping settings in step. See ../../README.md.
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

	"github.com/scholay-xsime/xsime/server/internal/config"
	"github.com/scholay-xsime/xsime/server/internal/site"
)

const usage = `xsime-server            run the server
xsime-server code       show the registration code
xsime-server code --new replace the registration code; the old one stops working
xsime-server accounts   list the accounts
xsime-server password ADDRESS   give an account a new password
xsime-server backup FILE        copy all data to a new file (FILE must not exist)
`

func main() {
	slog.SetDefault(slog.New(slog.NewTextHandler(os.Stderr, nil)))
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, "xsime-server:", err)
		os.Exit(1)
	}
}

func run(arguments []string) error {
	// The database holds account data: owner-only.
	syscall.Umask(0o077)
	cfg, err := config.Load()
	if err != nil {
		return err
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()
	db, err := site.Open(ctx, filepath.Join(cfg.DataDir, "server.db"))
	if err != nil {
		return err
	}
	defer db.Close()
	s := site.New(*cfg, db)

	command := ""
	if len(arguments) > 0 {
		command = arguments[0]
	}
	switch {
	case command == "":
		return serve(ctx, cfg, s)
	case command == "code" && len(arguments) == 1:
		code, _, err := s.RegistrationCode()
		if err == nil {
			fmt.Println(code)
		}
		return err
	case command == "code" && len(arguments) == 2 && arguments[1] == "--new":
		code, err := s.NewRegistrationCode()
		if err == nil {
			fmt.Println(code)
		}
		return err
	case command == "accounts" && len(arguments) == 1:
		list, err := s.Accounts()
		for _, one := range list {
			fmt.Printf("%s\t%s\t%d devices\n", one.Email, one.Created.Format("2006-01-02"), one.Devices)
		}
		return err
	case command == "password" && len(arguments) == 2:
		password, err := s.ResetPassword(arguments[1])
		if err == nil {
			fmt.Println(password)
		}
		return err
	case command == "backup" && len(arguments) == 2:
		return s.Backup(arguments[1])
	}
	fmt.Fprint(os.Stderr, usage)
	return errors.New("unknown command")
}

func serve(ctx context.Context, cfg *config.Config, s *site.Site) error {
	if err := s.Tidy(); err != nil {
		return err
	}
	if cfg.Practice {
		slog.Warn("XSIME_PRACTICE=on: the /local routes let anybody on this machine play the owner. For tests only.")
	}
	// The first draft of this server kept its data in xsime.db and spoke a protocol
	// no app ever used. Nothing of it is read; whoever ran it is told, not left to wonder.
	if _, err := os.Stat(filepath.Join(cfg.DataDir, "xsime.db")); err == nil {
		slog.Warn("xsime.db in the data folder is from an earlier draft of this server and is not read: accounts made with it have to be registered again. Delete the file when you no longer need it. / 数据目录里的 xsime.db 来自这个服务器更早的草稿版本，现在不再读取：当时的账号需要重新注册。确认不需要后可以删掉这个文件。")
	}
	if cfg.Registration == "code" {
		code, made, err := s.RegistrationCode()
		if err != nil {
			return err
		}
		// Shown once, when it is made, to whoever starts the server. Logs are kept
		// and passed around; a code in every start's log would go with them.
		if made {
			fmt.Fprintf(os.Stderr, "\n  Registration code / 注册码: %s\n  Shown this once. Later: xsime-server code / 只显示这一次，以后用 xsime-server code 查看\n\n", code)
		}
	}
	go s.Run(ctx.Done())

	srv := &http.Server{
		Addr:              cfg.Listen,
		Handler:           s.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      60 * time.Second,
		IdleTimeout:       120 * time.Second,
		MaxHeaderBytes:    16 << 10,
	}
	failed := make(chan error, 1)
	go func() { failed <- srv.ListenAndServe() }()
	slog.Info("listening", "addr", cfg.Listen, "origin", cfg.Origin, "version", site.Version, "registration", cfg.Registration)

	select {
	case err := <-failed:
		return err
	case <-ctx.Done():
	}
	// Open streams would keep a polite shutdown waiting for its whole time limit.
	shutdown, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	if err := srv.Shutdown(shutdown); err != nil {
		srv.Close()
	}
	return nil
}
