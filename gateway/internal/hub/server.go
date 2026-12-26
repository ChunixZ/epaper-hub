package hub

import (
	"context"
	"database/sql"
	"encoding/json"
	"io"
	"log"
	"net/http"
	"net/http/httputil"
	"net/url"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

type registryTokenKey struct{}

type object = map[string]any
type server struct {
	fontDir  string
	fontLock sync.Mutex
	push     pushHub
	db       *sql.DB
	ota      string
	releases sync.RWMutex
	auth     *http.Client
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

func New(db *sql.DB, data string, transport http.RoundTripper) http.Handler {
	s := &server{db: db, fontDir: filepath.Join(data, "x4-fonts"), ota: filepath.Join(data, "ota"), auth: &http.Client{Transport: transport, Timeout: 5 * time.Second}}
	mux := http.NewServeMux()
	worker := &httputil.ReverseProxy{Transport: transport, Rewrite: func(p *httputil.ProxyRequest) {
		p.SetURL(&url.URL{Scheme: "http", Host: "worker"})
		p.SetXForwarded()
	}, ModifyResponse: s.recordRefresh}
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
	device("GET /api/v1/ota/latest", s.waveInfo)
	device("GET /api/v1/ota/firmware.bin", s.waveDownload)
	admin("GET /api/admin/ota", s.waveInfo)
	admin("POST /api/admin/ota/upload", s.waveUpload)
	admin("DELETE /api/admin/ota", s.waveDelete)
	device("GET /api/v1/ota/xteink-x4/{name}", s.x4Download)
	admin("GET /api/admin/ota/xteink-x4", s.history)
	admin("POST /api/admin/ota/xteink-x4", s.publish)
	mux.HandleFunc("GET /kiosk", func(w http.ResponseWriter, r *http.Request) { http.ServeFile(w, r, "frontend/dist/kiosk.html") })
	mux.Handle("/", http.FileServer(http.Dir("frontend/dist")))
	return s.checkReader(mux)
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
