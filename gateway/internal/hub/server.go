package hub

import (
	"compress/gzip"
	"context"
	"database/sql"
	"encoding/json"
	"io"
	"log"
	"net"
	"net/http"
	"net/http/httputil"
	"net/url"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

type registryTokenKey struct{}
type sessionTokenKey struct{}

type object = map[string]any

// Handler wraps the HTTP router and exposes Close for graceful SSE shutdown.
type Handler struct {
	s *server
	h http.Handler
}

func (h *Handler) ServeHTTP(w http.ResponseWriter, r *http.Request) { h.h.ServeHTTP(w, r) }
func (h *Handler) Close()                                           { h.s.push.closeAll() }

type server struct {
	fontDir    string
	fontLock   sync.Mutex
	push       pushHub
	db         *sql.DB
	dbWrite    sync.Mutex
	ota        string
	releases   sync.RWMutex
	auth       *http.Client
	pushClient *http.Client
	sessions   sessionStore
}

func respond(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(code)
	json.NewEncoder(w).Encode(v)
}

func fail(w http.ResponseWriter, code int, msg string) { respond(w, code, object{"detail": msg}) }

func internalError(w http.ResponseWriter, err error) {
	log.Print(err)
	fail(w, 500, "Gateway storage error")
}

func forwardedFor(r *http.Request) string {
	if v := strings.TrimSpace(r.Header.Get("X-Forwarded-For")); v != "" {
		return v
	}
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err == nil && host != "" {
		return host
	}
	return r.RemoteAddr
}

func isBrowserKioskPath(path string) bool {
	return path == "/api/v1/kiosk/snapshot" ||
		path == "/api/v1/render/screen.png" ||
		path == "/api/v1/mijia/toggle" ||
		path == "/api/v1/ai/ask"
}

func New(db *sql.DB, data string, transport http.RoundTripper) *Handler {
	s := &server{
		db:         db,
		fontDir:    filepath.Join(data, "x4-fonts"),
		ota:        filepath.Join(data, "ota"),
		auth:       &http.Client{Transport: transport, Timeout: 5 * time.Second},
		pushClient: &http.Client{Transport: transport, Timeout: 15 * time.Second},
	}
	mux := http.NewServeMux()
	worker := &httputil.ReverseProxy{
		Transport: transport,
		Rewrite: func(p *httputil.ProxyRequest) {
			p.SetURL(&url.URL{Scheme: "http", Host: "worker"})
			p.SetXForwarded()
			path := p.In.URL.Path
			if strings.HasPrefix(path, "/api/admin/") && p.In.Header.Get("X-Admin-Password") == "" {
				if pw, tok, ok := s.sessions.lookup(p.In); ok {
					p.Out.Header.Set("X-Admin-Password", pw)
					p.Out = p.Out.WithContext(context.WithValue(p.Out.Context(), sessionTokenKey{}, tok))
				}
			}
			if isBrowserKioskPath(path) && p.In.Header.Get("X-Device-Token") == "" && p.In.Header.Get("X-Device-Id") == "" {
				if pw, _, ok := s.sessions.lookup(p.In); ok {
					if tok, ok := s.fetchRegistryToken(p.In, pw); ok && tok != "" {
						p.Out.Header.Set("X-Device-Token", tok)
					}
				}
			}
		},
		ModifyResponse: s.modifyWorkerResponse,
	}
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, r *http.Request) {
		respond(w, 200, object{"ok": true})
	})
	mux.HandleFunc("GET /api/admin/session", s.adminSession)
	mux.HandleFunc("POST /api/admin/login", s.adminLogin)
	mux.HandleFunc("POST /api/admin/logout", s.adminLogout)
	mux.Handle("/api/", worker)
	admin := func(pattern string, h http.HandlerFunc) { mux.Handle(pattern, s.authorize("admin", h)) }
	device := func(pattern string, h http.HandlerFunc) { mux.Handle(pattern, s.authorize("device", h)) }
	mux.Handle("GET /api/admin/devices", s.authorize("registry", s.list))
	admin("POST /api/admin/devices", s.register)
	admin("PUT /api/admin/devices/{id}/profile", s.profile)
	admin("POST /api/admin/devices/{id}/restore", s.profile)
	admin("GET /api/admin/x4-fonts", s.fonts)
	admin("POST /api/admin/x4-fonts/{family}", s.fonts)
	mux.HandleFunc("GET /api/v1/x4/fonts/{file}", s.fonts)
	admin("GET /api/admin/x4-dashboard/{reader}", s.dashboard)
	admin("PUT /api/admin/x4-dashboard/{reader}", s.dashboard)
	admin("GET /api/admin/x4-dashboard/{reader}/push", s.pushAdmin)
	admin("POST /api/admin/x4-dashboard/{reader}/push", s.pushAdmin)
	device("GET /api/v1/x4/stream", s.stream)
	device("POST /api/v1/x4/ack", s.pushAck)
	admin("DELETE /api/admin/devices/{id}", s.remove)
	device("POST /api/v1/telemetry", s.telemetry)
	device("GET /api/v1/devices/xteink-x4", s.readers)
	device("GET /api/v1/devices/{id}/reporting", s.reporting)
	device("PUT /api/v1/devices/{id}/reporting", s.reporting)
	admin("GET /api/admin/devices/{id}/reporting", s.reporting)
	admin("PUT /api/admin/devices/{id}/reporting", s.reporting)
	device("GET /api/v1/ota/latest", s.waveInfo)
	device("GET /api/v1/ota/firmware.bin", s.waveDownload)
	admin("GET /api/admin/ota", s.waveInfo)
	admin("POST /api/admin/ota/upload", s.waveUpload)
	admin("DELETE /api/admin/ota", s.waveDelete)
	device("GET /api/v1/ota/xteink-x4/{name}", s.x4Download)
	admin("GET /api/admin/ota/xteink-x4", s.history)
	admin("POST /api/admin/ota/xteink-x4", s.publish)
	mux.Handle("GET /kiosk", staticMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.ServeFile(w, r, "frontend/dist/kiosk.html")
	})))
	mux.Handle("/", staticMiddleware(http.FileServer(http.Dir("frontend/dist"))))
	return &Handler{s: s, h: s.securityMiddleware(s.checkReader(mux))}
}

func (s *server) modifyWorkerResponse(res *http.Response) error {
	if res.Header.Get("X-Admin-Password-Changed") == "1" {
		res.Header.Del("X-Admin-Password-Changed")
		s.sessions.clear()
	}
	if res.StatusCode == 401 && res.Request != nil {
		if tok, _ := res.Request.Context().Value(sessionTokenKey{}).(string); tok != "" {
			s.sessions.evict(tok)
			res.Header.Add("Set-Cookie", (&http.Cookie{
				Name:     sessionCookieName,
				Value:    "",
				Path:     "/",
				HttpOnly: true,
				SameSite: http.SameSiteStrictMode,
				MaxAge:   -1,
			}).String())
		}
	}
	if res.StatusCode == 200 && res.Request != nil && res.Request.Method == "DELETE" && strings.HasPrefix(res.Request.URL.Path, "/api/admin/x4-pairing/") {
		suffix := strings.TrimPrefix(res.Request.URL.Path, "/api/admin/x4-pairing/")
		if x4Suffix.MatchString(suffix) {
			s.push.disconnect(x4ID + ":" + suffix)
		}
	}
	return s.recordRefresh(res)
}

func (s *server) securityMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		h := w.Header()
		h.Set("X-Content-Type-Options", "nosniff")
		h.Set("X-Frame-Options", "SAMEORIGIN")
		h.Set("Referrer-Policy", "no-referrer")
		if !strings.HasPrefix(r.URL.Path, "/api/") && r.URL.Path != "/healthz" {
			h.Set("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; media-src 'self' blob:; connect-src 'self'; object-src 'none'; base-uri 'self'; frame-ancestors 'self'")
		}
		if r.Method == "POST" || r.Method == "PUT" || r.Method == "PATCH" || r.Method == "DELETE" {
			if strings.EqualFold(r.Header.Get("Sec-Fetch-Site"), "cross-site") {
				fail(w, 403, "Cross-origin request blocked")
				return
			}
			if origin := strings.TrimSpace(r.Header.Get("Origin")); origin != "" && !strings.EqualFold(origin, "null") {
				u, err := url.Parse(origin)
				if err != nil || !strings.EqualFold(u.Host, r.Host) {
					fail(w, 403, "Cross-origin request blocked")
					return
				}
			}
		}
		next.ServeHTTP(w, r)
	})
}

func isCompressiblePath(path string) bool {
	if path == "/" || path == "/kiosk" {
		return true
	}
	switch strings.ToLower(filepath.Ext(path)) {
	case ".html", ".js", ".css", ".svg", ".json":
		return true
	}
	return false
}

type gzipResponseWriter struct {
	http.ResponseWriter
	gz          *gzip.Writer
	wroteHeader bool
	bypass      bool
}

func (g *gzipResponseWriter) WriteHeader(code int) {
	if g.wroteHeader {
		return
	}
	g.wroteHeader = true
	if code < 200 || code == http.StatusNoContent || code == http.StatusNotModified || code >= 300 {
		g.bypass = true
		g.ResponseWriter.WriteHeader(code)
		return
	}
	g.Header().Del("Content-Length")
	g.Header().Set("Content-Encoding", "gzip")
	g.ResponseWriter.WriteHeader(code)
}

func (g *gzipResponseWriter) Write(b []byte) (int, error) {
	if !g.wroteHeader {
		g.WriteHeader(http.StatusOK)
	}
	if g.bypass {
		return g.ResponseWriter.Write(b)
	}
	if g.gz == nil {
		g.gz = gzip.NewWriter(g.ResponseWriter)
	}
	return g.gz.Write(b)
}

func (g *gzipResponseWriter) Close() {
	if g.gz != nil {
		_ = g.gz.Close()
	}
}

func staticMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		p := r.URL.Path
		switch {
		case p == "/" || p == "/kiosk" || strings.HasSuffix(p, ".html"):
			w.Header().Set("Cache-Control", "no-cache")
		case strings.HasPrefix(p, "/assets/"):
			w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
		default:
			w.Header().Set("Cache-Control", "public, max-age=3600")
		}
		if r.Method == "GET" && r.Header.Get("Range") == "" && isCompressiblePath(p) && strings.Contains(r.Header.Get("Accept-Encoding"), "gzip") {
			w.Header().Add("Vary", "Accept-Encoding")
			gw := &gzipResponseWriter{ResponseWriter: w}
			defer gw.Close()
			next.ServeHTTP(gw, r)
			return
		}
		next.ServeHTTP(w, r)
	})
}

// Use one credential verifier for native and proxied APIs. Never accept a
// registry token from the public request, even if the worker returns none.
func (s *server) authorize(scope string, next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		check, _ := http.NewRequestWithContext(r.Context(), "GET", "http://worker/internal/"+scope, nil)
		for _, k := range []string{"X-Device-Token", "X-Admin-Password"} {
			if v := r.Header.Get(k); v != "" {
				check.Header.Set(k, v)
			}
		}
		if fwd := forwardedFor(r); fwd != "" {
			check.Header.Set("X-Forwarded-For", fwd)
		}
		var usedSessionToken string
		if (scope == "admin" || scope == "registry") && check.Header.Get("X-Admin-Password") == "" {
			if pw, tok, ok := s.sessions.lookup(r); ok {
				check.Header.Set("X-Admin-Password", pw)
				usedSessionToken = tok
			}
		}
		if scope == "device" && (strings.HasPrefix(r.URL.Path, "/api/v1/x4/") || strings.HasPrefix(r.URL.Path, "/api/v1/ota/xteink-x4/")) {
			check.Header.Set("X-Device-Id", r.Header.Get("X-Device-Id"))
		}
		resp, err := s.auth.Do(check)
		if err != nil {
			fail(w, 503, "Worker unavailable")
			return
		}
		defer resp.Body.Close()
		if resp.StatusCode != 200 {
			io.Copy(io.Discard, resp.Body)
			if resp.StatusCode == 401 && usedSessionToken != "" {
				s.sessions.evict(usedSessionToken)
				clearSessionCookie(w, r)
			}
			fail(w, resp.StatusCode, "Authentication failed")
			return
		}
		if scope == "registry" {
			var v struct {
				Token string `json:"device_token"`
			}
			if json.NewDecoder(resp.Body).Decode(&v) != nil {
				fail(w, 502, "Invalid worker response")
				return
			}
			r = r.WithContext(context.WithValue(r.Context(), registryTokenKey{}, v.Token))
		} else {
			io.Copy(io.Discard, resp.Body)
		}
		next(w, r)
	}
}
