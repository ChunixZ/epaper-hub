package hub

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"io"
	"net/http"
	"strings"
	"sync"
	"time"
)

const (
	sessionCookieName = "epaper_session"
	sessionTTL        = 7 * 24 * time.Hour
	maxAdminSessions  = 64
)

type adminSession struct {
	password string
	expires  time.Time
	lastSeen time.Time
}

type sessionStore struct {
	mu       sync.Mutex
	sessions map[string]adminSession
}

func (st *sessionStore) create(password string) string {
	var raw [32]byte
	if _, err := rand.Read(raw[:]); err != nil {
		return ""
	}
	token := hex.EncodeToString(raw[:])
	now := time.Now()
	st.mu.Lock()
	defer st.mu.Unlock()
	if st.sessions == nil {
		st.sessions = make(map[string]adminSession)
	}
	for k, v := range st.sessions {
		if now.After(v.expires) {
			delete(st.sessions, k)
		}
	}
	for len(st.sessions) >= maxAdminSessions {
		var oldestKey string
		var oldestTime time.Time
		for k, v := range st.sessions {
			if oldestKey == "" || v.lastSeen.Before(oldestTime) {
				oldestKey = k
				oldestTime = v.lastSeen
			}
		}
		if oldestKey == "" {
			break
		}
		delete(st.sessions, oldestKey)
	}
	st.sessions[token] = adminSession{
		password: password,
		expires:  now.Add(sessionTTL),
		lastSeen: now,
	}
	return token
}

func (st *sessionStore) lookup(r *http.Request) (password, token string, ok bool) {
	c, err := r.Cookie(sessionCookieName)
	if err != nil || c.Value == "" {
		return "", "", false
	}
	now := time.Now()
	st.mu.Lock()
	defer st.mu.Unlock()
	sess, exists := st.sessions[c.Value]
	if !exists {
		return "", "", false
	}
	if now.After(sess.expires) {
		delete(st.sessions, c.Value)
		return "", "", false
	}
	sess.lastSeen = now
	st.sessions[c.Value] = sess
	return sess.password, c.Value, true
}

func (st *sessionStore) evict(token string) {
	if token == "" {
		return
	}
	st.mu.Lock()
	delete(st.sessions, token)
	st.mu.Unlock()
}

func (st *sessionStore) clear() {
	st.mu.Lock()
	clear(st.sessions)
	st.mu.Unlock()
}

func isSecureRequest(r *http.Request) bool {
	if r.TLS != nil {
		return true
	}
	return strings.EqualFold(strings.TrimSpace(r.Header.Get("X-Forwarded-Proto")), "https")
}

func setSessionCookie(w http.ResponseWriter, r *http.Request, token string) {
	http.SetCookie(w, &http.Cookie{
		Name:     sessionCookieName,
		Value:    token,
		Path:     "/",
		HttpOnly: true,
		Secure:   isSecureRequest(r),
		SameSite: http.SameSiteStrictMode,
		MaxAge:   int(sessionTTL.Seconds()),
	})
}

func clearSessionCookie(w http.ResponseWriter, r *http.Request) {
	http.SetCookie(w, &http.Cookie{
		Name:     sessionCookieName,
		Value:    "",
		Path:     "/",
		HttpOnly: true,
		Secure:   isSecureRequest(r),
		SameSite: http.SameSiteStrictMode,
		MaxAge:   -1,
	})
}

func (s *server) verifyWorkerAdmin(r *http.Request, password string) (int, string, error) {
	req, err := http.NewRequestWithContext(r.Context(), "GET", "http://worker/internal/admin", nil)
	if err != nil {
		return 500, "", err
	}
	if password != "" {
		req.Header.Set("X-Admin-Password", password)
	}
	if fwd := forwardedFor(r); fwd != "" {
		req.Header.Set("X-Forwarded-For", fwd)
	}
	resp, err := s.auth.Do(req)
	if err != nil {
		return 503, "Worker unavailable", err
	}
	defer resp.Body.Close()
	body, _ := io.ReadAll(io.LimitReader(resp.Body, 4096))
	if resp.StatusCode == 200 {
		return 200, "", nil
	}
	var detail struct {
		Detail string `json:"detail"`
	}
	if json.Unmarshal(body, &detail) == nil && detail.Detail != "" {
		return resp.StatusCode, detail.Detail, nil
	}
	return resp.StatusCode, "Authentication failed", nil
}

func (s *server) fetchRegistryToken(r *http.Request, password string) (string, bool) {
	req, err := http.NewRequestWithContext(r.Context(), "GET", "http://worker/internal/registry", nil)
	if err != nil {
		return "", false
	}
	if password != "" {
		req.Header.Set("X-Admin-Password", password)
	}
	resp, err := s.auth.Do(req)
	if err != nil {
		return "", false
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		io.Copy(io.Discard, resp.Body)
		return "", false
	}
	var v struct {
		Token string `json:"device_token"`
	}
	if json.NewDecoder(resp.Body).Decode(&v) != nil {
		return "", false
	}
	return v.Token, true
}

func (s *server) adminSession(w http.ResponseWriter, r *http.Request) {
	code, _, err := s.verifyWorkerAdmin(r, "")
	if err != nil {
		fail(w, 503, "Worker unavailable")
		return
	}
	if code == 200 {
		respond(w, 200, object{"authenticated": true, "password_required": false})
		return
	}
	if pw := r.Header.Get("X-Admin-Password"); pw != "" {
		c, _, err := s.verifyWorkerAdmin(r, pw)
		if err != nil {
			fail(w, 503, "Worker unavailable")
			return
		}
		respond(w, 200, object{"authenticated": c == 200, "password_required": true})
		return
	}
	if pw, tok, ok := s.sessions.lookup(r); ok {
		c, _, err := s.verifyWorkerAdmin(r, pw)
		if err != nil {
			fail(w, 503, "Worker unavailable")
			return
		}
		if c == 200 {
			respond(w, 200, object{"authenticated": true, "password_required": true})
			return
		}
		s.sessions.evict(tok)
		clearSessionCookie(w, r)
	}
	respond(w, 200, object{"authenticated": false, "password_required": true})
}

func (s *server) adminLogin(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Password string `json:"password"`
	}
	if !decode(w, r, &in) {
		return
	}
	openCode, _, err := s.verifyWorkerAdmin(r, "")
	if err != nil {
		fail(w, 503, "Worker unavailable")
		return
	}
	if openCode == 200 {
		respond(w, 200, object{"ok": true, "authenticated": true, "password_required": false})
		return
	}
	if in.Password == "" {
		fail(w, 401, "Admin authentication required")
		return
	}
	code, msg, err := s.verifyWorkerAdmin(r, in.Password)
	if err != nil {
		fail(w, 503, "Worker unavailable")
		return
	}
	if code != 200 {
		fail(w, code, msg)
		return
	}
	token := s.sessions.create(in.Password)
	if token == "" {
		fail(w, 500, "Failed to create session")
		return
	}
	setSessionCookie(w, r, token)
	respond(w, 200, object{"ok": true, "authenticated": true, "password_required": true})
}

func (s *server) adminLogout(w http.ResponseWriter, r *http.Request) {
	if _, tok, ok := s.sessions.lookup(r); ok {
		s.sessions.evict(tok)
	}
	clearSessionCookie(w, r)
	respond(w, 200, object{"ok": true})
}
