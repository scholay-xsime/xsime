package site

import (
	"embed"
	"net/http"
	"path"
)

//go:embed pages
var pages embed.FS

// The pages are files as they are: a script fills in who is signed in. Nothing
// from outside this server is loaded, and no page may be shown inside another.
const pagePolicy = "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self'; form-action 'none'; frame-ancestors 'none'; base-uri 'none'"

func (s *Site) pageRoutes(mux *http.ServeMux) {
	serve := func(file, kind string) http.HandlerFunc {
		data, err := pages.ReadFile(path.Join("pages", file))
		if err != nil {
			panic(err)
		}
		return func(w http.ResponseWriter, _ *http.Request) {
			w.Header().Set("Content-Type", kind)
			w.Header().Set("Content-Security-Policy", pagePolicy)
			w.Header().Set("Cache-Control", "no-cache")
			w.Write(data)
		}
	}
	const html = "text/html; charset=utf-8"
	mux.HandleFunc("GET /{$}", serve("home.html", html))
	mux.HandleFunc("GET /account/{$}", serve("account.html", html))
	mux.HandleFunc("GET /account/authorize/{$}", serve("authorize.html", html))
	mux.HandleFunc("GET /privacy/{$}", serve("privacy.html", html))
	mux.HandleFunc("GET /assets/site.css", serve("site.css", "text/css; charset=utf-8"))
	mux.HandleFunc("GET /assets/site.js", serve("site.js", "text/javascript; charset=utf-8"))
}
