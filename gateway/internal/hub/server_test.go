package hub

import (
	"context"
	"database/sql"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	_ "modernc.org/sqlite"
)

type mockWorker struct {
	mu          sync.Mutex
	adminPass   string
	deviceToken string
	lastHeaders http.Header
}

func (m *mockWorker) RoundTrip(r *http.Request) (*http.Response, error) {
	m.mu.Lock()
	adminPass := m.adminPass
	deviceToken := m.deviceToken
	m.lastHeaders = r.Header.Clone()
	m.mu.Unlock()

	resp := func(code int, body string, hdr http.Header) *http.Response {
		if hdr == nil {
			hdr = http.Header{"Content-Type": []string{"application/json"}}
		}
		return &http.Response{
			StatusCode: code,
			Header:     hdr,
			Body:       io.NopCloser(strings.NewReader(body)),
			Request:    r,
		}
	}

	switch r.URL.Path {
	case "/internal/admin":
		if adminPass == "" || r.Header.Get("X-Admin-Password") == adminPass {
			return resp(200, "{}", nil), nil
		}
		return resp(401, `{"detail":"Admin authentication required"}`, nil), nil
	case "/internal/registry":
		if adminPass == "" || r.Header.Get("X-Admin-Password") == adminPass {
			return resp(200, `{"device_token":"`+deviceToken+`"}`, nil), nil
		}
		return resp(401, `{"detail":"Admin authentication required"}`, nil), nil
	case "/internal/device":
		if deviceToken == "" || r.Header.Get("X-Device-Token") == deviceToken {
			return resp(200, "{}", nil), nil
		}
		return resp(401, `{"detail":"Device token required"}`, nil), nil
	case "/api/admin/overview":
		if adminPass != "" && r.Header.Get("X-Admin-Password") != adminPass {
			return resp(401, `{"detail":"Admin authentication required"}`, nil), nil
		}
		return resp(200, `{"ok":true}`, nil), nil
	case "/api/admin/secrets":
		if adminPass != "" && r.Header.Get("X-Admin-Password") != adminPass {
			return resp(401, `{"detail":"Admin authentication required"}`, nil), nil
		}
		m.mu.Lock()
		m.adminPass = "rotated-pass"
		m.mu.Unlock()
		hdr := http.Header{
			"Content-Type":             []string{"application/json"},
			"X-Admin-Password-Changed": []string{"1"},
		}
		return resp(200, `{"ok":true}`, hdr), nil
	case "/api/v1/kiosk/snapshot":
		if deviceToken != "" && r.Header.Get("X-Device-Token") != deviceToken {
			return resp(401, `{"detail":"Device token required"}`, nil), nil
		}
		return resp(200, `{"ts":1}`, nil), nil
	default:
		if strings.HasPrefix(r.URL.Path, "/api/admin/x4-pairing/") && r.Method == "DELETE" {
			return resp(200, `{"ok":true}`, nil), nil
		}
		return resp(404, `{"detail":"not found"}`, nil), nil
	}
}

func newTestDB(t *testing.T) *sql.DB {
	t.Helper()
	db, err := sql.Open("sqlite", "file:"+t.TempDir()+"/test.db?_pragma=busy_timeout(5000)&_pragma=journal_mode(WAL)&_pragma=synchronous(NORMAL)&_txlock=immediate")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { db.Close() })
	db.SetMaxOpenConns(4)
	for _, stmt := range []string{
		"CREATE TABLE kv_settings (k TEXT PRIMARY KEY, v TEXT NOT NULL)",
		"CREATE TABLE telemetry (ts INTEGER, temp_c REAL, hum_pct REAL, bat_v REAL, bat_pct INTEGER, mode TEXT, usb_powered INTEGER)",
		"CREATE TABLE lan_hosts (id INTEGER PRIMARY KEY, name TEXT, show_on_epd INTEGER DEFAULT 0, sort_order INTEGER DEFAULT 0)",
	} {
		if _, err := db.Exec(stmt); err != nil {
			t.Fatal(err)
		}
	}
	return db
}

func TestHealthAndSecurityHeaders(t *testing.T) {
	db := newTestDB(t)
	h := New(db, t.TempDir(), &mockWorker{})
	w := httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("GET", "/healthz", nil))
	if w.Code != 200 {
		t.Fatalf("healthz got %d", w.Code)
	}
	if w.Header().Get("X-Content-Type-Options") != "nosniff" ||
		w.Header().Get("X-Frame-Options") != "SAMEORIGIN" ||
		w.Header().Get("Referrer-Policy") != "no-referrer" {
		t.Fatalf("missing security headers: %v", w.Header())
	}

	// Cross-origin POST blocked
	req := httptest.NewRequest("POST", "/api/admin/logout", nil)
	req.Host = "127.0.0.1:8080"
	req.Header.Set("Origin", "https://evil.example")
	w = httptest.NewRecorder()
	h.ServeHTTP(w, req)
	if w.Code != 403 {
		t.Fatalf("cross-origin POST got %d want 403", w.Code)
	}

	// Same-origin POST allowed
	req = httptest.NewRequest("POST", "/api/admin/logout", nil)
	req.Host = "127.0.0.1:8080"
	req.Header.Set("Origin", "http://127.0.0.1:8080")
	w = httptest.NewRecorder()
	h.ServeHTTP(w, req)
	if w.Code != 200 {
		t.Fatalf("same-origin POST got %d want 200", w.Code)
	}
}

func TestAdminCookieSessionAndInvalidation(t *testing.T) {
	db := newTestDB(t)
	worker := &mockWorker{adminPass: "secret123", deviceToken: "devtok-99"}
	h := New(db, t.TempDir(), worker)

	// Unauthenticated session check returns 200 with authenticated=false
	w := httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("GET", "/api/admin/session", nil))
	if w.Code != 200 {
		t.Fatalf("session got %d", w.Code)
	}
	var state map[string]any
	if err := json.Unmarshal(w.Body.Bytes(), &state); err != nil || state["authenticated"] != false || state["password_required"] != true {
		t.Fatalf("unexpected session state: %s", w.Body.String())
	}

	// Wrong password -> 401
	w = httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/admin/login", strings.NewReader(`{"password":"wrong"}`)))
	if w.Code != 401 {
		t.Fatalf("bad login got %d want 401", w.Code)
	}

	// Valid login -> 200 + HttpOnly cookie
	w = httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/admin/login", strings.NewReader(`{"password":"secret123"}`)))
	if w.Code != 200 {
		t.Fatalf("login got %d: %s", w.Code, w.Body.String())
	}
	cookies := w.Result().Cookies()
	if len(cookies) != 1 || cookies[0].Name != sessionCookieName || !cookies[0].HttpOnly || cookies[0].SameSite != http.SameSiteStrictMode {
		t.Fatalf("unexpected cookies: %+v", cookies)
	}
	cookie := cookies[0]

	// Cookie grants access to Go-native admin route, proxied admin route, and browser kiosk snapshot
	for _, path := range []string{"/api/admin/devices", "/api/admin/overview", "/api/v1/kiosk/snapshot"} {
		req := httptest.NewRequest("GET", path, nil)
		req.AddCookie(cookie)
		w = httptest.NewRecorder()
		h.ServeHTTP(w, req)
		if w.Code != 200 {
			t.Fatalf("cookie GET %s got %d: %s", path, w.Code, w.Body.String())
		}
	}

	// Password rotation response header strips internal header and revokes all sessions
	req := httptest.NewRequest("PUT", "/api/admin/secrets", strings.NewReader(`{"admin_password":"rotated-pass"}`))
	req.AddCookie(cookie)
	w = httptest.NewRecorder()
	h.ServeHTTP(w, req)
	if w.Code != 200 || w.Header().Get("X-Admin-Password-Changed") != "" {
		t.Fatalf("secrets update got %d header=%q", w.Code, w.Header().Get("X-Admin-Password-Changed"))
	}

	// Old cookie is now rejected
	req = httptest.NewRequest("GET", "/api/admin/devices", nil)
	req.AddCookie(cookie)
	w = httptest.NewRecorder()
	h.ServeHTTP(w, req)
	if w.Code != 401 {
		t.Fatalf("revoked cookie got %d want 401", w.Code)
	}
}

func TestTelemetryUnknownDeviceAndRegisterValidation(t *testing.T) {
	db := newTestDB(t)
	h := New(db, t.TempDir(), &mockWorker{})

	// Unknown explicit device_id -> 404
	w := httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/v1/telemetry?device_id=no-such-dev", strings.NewReader(`{"bat_pct":50}`)))
	if w.Code != 404 {
		t.Fatalf("unknown telemetry device got %d want 404", w.Code)
	}

	// Bad X4 suffix rejected
	w = httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/admin/devices", strings.NewReader(`{"id":"xteink-x4:bad id!","name":"Bad"}`)))
	if w.Code != 422 {
		t.Fatalf("bad x4 id got %d want 422", w.Code)
	}

	// Overly long name rejected
	longName := strings.Repeat("字", 65)
	w = httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/admin/devices", strings.NewReader(`{"name":"`+longName+`"}`)))
	if w.Code != 422 {
		t.Fatalf("long name got %d want 422", w.Code)
	}
}

func TestPushCloseAllAndPairingRevoke(t *testing.T) {
	db := newTestDB(t)
	h := New(db, t.TempDir(), &mockWorker{})

	// Register an X4 reader xteink-x4:desk1
	w := httptest.NewRecorder()
	h.ServeHTTP(w, httptest.NewRequest("POST", "/api/admin/devices", strings.NewReader(`{"id":"xteink-x4:desk1","name":"Desk"}`)))
	if w.Code != 200 {
		t.Fatalf("register desk1 got %d", w.Code)
	}

	// Start an SSE stream in a goroutine
	ts := httptest.NewServer(h)
	defer ts.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	req, _ := http.NewRequestWithContext(ctx, "GET", ts.URL+"/api/v1/x4/stream", nil)
	req.Header.Set("X-Device-Id", "desk1")
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()

	// Wait briefly until stream registers
	deadline := time.Now().Add(time.Second)
	for time.Now().Before(deadline) {
		h.s.push.Lock()
		online := h.s.push.readers["xteink-x4:desk1"] != nil && h.s.push.readers["xteink-x4:desk1"].stream != nil
		h.s.push.Unlock()
		if online {
			break
		}
		time.Sleep(10 * time.Millisecond)
	}

	// Revoking pairing disconnects SSE stream immediately
	delReq, _ := http.NewRequest("DELETE", ts.URL+"/api/admin/x4-pairing/desk1", nil)
	delResp, err := http.DefaultClient.Do(delReq)
	if err != nil || delResp.StatusCode != 200 {
		t.Fatalf("revoke pairing err=%v resp=%v", err, delResp)
	}
	delResp.Body.Close()

	done := make(chan struct{})
	go func() {
		io.Copy(io.Discard, resp.Body)
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("SSE stream did not close after pairing revocation")
	}

	// Also verify Close() terminates remaining streams cleanly
	req2, _ := http.NewRequestWithContext(ctx, "GET", ts.URL+"/api/v1/x4/stream", nil)
	resp2, err := http.DefaultClient.Do(req2)
	if err != nil {
		t.Fatal(err)
	}
	defer resp2.Body.Close()
	h.Close()
	done2 := make(chan struct{})
	go func() {
		io.Copy(io.Discard, resp2.Body)
		close(done2)
	}()
	select {
	case <-done2:
	case <-time.After(time.Second):
		t.Fatal("SSE stream did not close after Handler.Close()")
	}
}

func TestConcurrentReadWriteDevices(t *testing.T) {
	db := newTestDB(t)
	h := New(db, t.TempDir(), &mockWorker{})
	var wg sync.WaitGroup
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for j := 0; j < 20; j++ {
				w := httptest.NewRecorder()
				h.ServeHTTP(w, httptest.NewRequest("GET", "/api/admin/devices", nil))
				if w.Code != 200 {
					t.Errorf("GET devices got %d", w.Code)
					return
				}
			}
		}()
	}
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for j := 0; j < 10; j++ {
				w := httptest.NewRecorder()
				h.ServeHTTP(w, httptest.NewRequest("POST", "/api/v1/telemetry", strings.NewReader(`{"bat_pct":80}`)))
				if w.Code != 200 {
					t.Errorf("POST telemetry got %d", w.Code)
					return
				}
			}
		}()
	}
	wg.Wait()
}
