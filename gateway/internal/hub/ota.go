package hub

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/sha256"
	"crypto/x509"
	_ "embed"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"sync"
	"time"
)

//go:embed x4.pem
var publicKey []byte
var imageName = regexp.MustCompile(`^[0-9a-f]{64}\.bin$`)

var pubKeyCache struct {
	mu  sync.RWMutex
	pem []byte
	key *ecdsa.PublicKey
}

func x4PublicKey() *ecdsa.PublicKey {
	pubKeyCache.mu.RLock()
	if pubKeyCache.key != nil && bytes.Equal(pubKeyCache.pem, publicKey) {
		key := pubKeyCache.key
		pubKeyCache.mu.RUnlock()
		return key
	}
	pubKeyCache.mu.RUnlock()

	pubKeyCache.mu.Lock()
	defer pubKeyCache.mu.Unlock()
	if pubKeyCache.key != nil && bytes.Equal(pubKeyCache.pem, publicKey) {
		return pubKeyCache.key
	}
	block, _ := pem.Decode(publicKey)
	if block == nil {
		return nil
	}
	k, err := x509.ParsePKIXPublicKey(block.Bytes)
	if err != nil {
		return nil
	}
	key, ok := k.(*ecdsa.PublicKey)
	if !ok {
		return nil
	}
	pubKeyCache.pem = append([]byte(nil), publicKey...)
	pubKeyCache.key = key
	return key
}

const channel = "epaper-hub/xteink-x4/v1"

type manifest struct {
	Version   string `json:"version,omitempty"`
	Channel   string `json:"channel"`
	Release   int32  `json:"release"`
	Size      int    `json:"size"`
	Hash      string `json:"sha256"`
	Signature string `json:"signature"`
}

func digest(b []byte) string { return fmt.Sprintf("%x", sha256.Sum256(b)) }

func (m manifest) valid() bool {
	if (m.Release < 4 && m.Version != "") || (m.Release >= 4 && !firmwareVersion.MatchString(m.Version)) || m.Channel != channel || m.Release < 1 || m.Size < 65536 || m.Size > 0x640000 || !imageName.MatchString(m.Hash+".bin") {
		return false
	}
	key := x4PublicKey()
	if key == nil {
		return false
	}
	sig, err := hex.DecodeString(m.Signature)
	h := sha256.Sum256([]byte(fmt.Sprintf("%s\n%d\n%d\n%s\n", channel, m.Release, m.Size, m.Hash)))
	return err == nil && m.Signature == strings.ToLower(m.Signature) && ecdsa.VerifyASN1(key, h[:], sig)
}

func (m manifest) matches(b []byte) bool {
	if m.Release >= 4 {
		embedded := x4Version.FindAllSubmatch(b, 2)
		if len(embedded) != 1 || string(embedded[0][1]) != m.Version {
			return false
		}
	}
	return m.valid() && len(b) == m.Size && digest(b) == m.Hash && b[0] == 0xe9 && b[12] == 5 && b[13] == 0 &&
		bytes.Contains(b, []byte("CROSSPOINT-BOARD-V1:x4;")) && bytes.Contains(b, fmt.Appendf(nil, "EPAPERHUB-X4-OTA-V1:%d;", m.Release))
}

func readManifest(path string) (manifest, error) {
	var m manifest
	b, err := os.ReadFile(path)
	if err != nil {
		return m, err
	}
	if json.Unmarshal(b, &m) != nil || !m.valid() {
		return m, errors.New("invalid signature or manifest")
	}
	return m, nil
}

func atomic(path string, b []byte) error {
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0750); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, ".publish-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = f.Write(b)
	if err == nil {
		err = f.Sync()
	}
	closeErr := f.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(f.Name(), path)
}

func putJSON(path string, v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	return atomic(path, b)
}

func upload(w http.ResponseWriter, r *http.Request, limit int) ([]byte, string, bool) {
	r.Body = http.MaxBytesReader(w, r.Body, int64(limit+65536))
	if r.ParseMultipartForm(int64(limit+65536)) != nil {
		fail(w, 400, "Invalid or oversized upload")
		return nil, "", false
	}
	f, header, err := r.FormFile("file")
	if err != nil {
		fail(w, 400, "Missing firmware")
		return nil, "", false
	}
	defer f.Close()
	b, err := io.ReadAll(f)
	if err != nil || len(b) < 65536 || len(b) > limit || b[0] != 0xe9 {
		fail(w, 400, "Invalid firmware size or header")
		return nil, "", false
	}
	return b, filepath.Base(header.Filename), true
}

func serveImage(w http.ResponseWriter, r *http.Request, path string) {
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Type", "application/octet-stream")
	http.ServeFile(w, r, path)
}

func (s *server) x4Download(w http.ResponseWriter, r *http.Request) {
	dir := filepath.Join(s.ota, x4ID)
	name := r.PathValue("name")
	if imageName.MatchString(name) {
		serveImage(w, r, filepath.Join(dir, name))
		return
	}
	if name != "latest" && name != "beta" {
		fail(w, 404, "Unknown X4 image")
		return
	}
	m, err := readManifest(filepath.Join(dir, name+".json"))
	if errors.Is(err, os.ErrNotExist) {
		fail(w, 404, "No X4 release")
		return
	}
	if err != nil {
		internalError(w, err)
		return
	}
	respond(w, 200, m)
}

func (s *server) history(w http.ResponseWriter, r *http.Request) {
	s.releases.RLock()
	defer s.releases.RUnlock()
	dir := filepath.Join(s.ota, x4ID)
	result := object{}
	seen := map[int32]manifest{}
	for _, name := range []string{"latest", "beta"} {
		m, err := readManifest(filepath.Join(dir, name+".json"))
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			internalError(w, err)
			return
		}
		result[name] = m
		seen[m.Release] = m
	}
	paths, _ := filepath.Glob(filepath.Join(dir, "history", "*.json"))
	for _, p := range paths {
		if m, err := readManifest(p); err == nil {
			seen[m.Release] = m
		}
	}
	list := []manifest{}
	for _, m := range seen {
		list = append(list, m)
	}
	slices.SortFunc(list, func(a, b manifest) int { return int(b.Release - a.Release) })
	result["history"] = list
	respond(w, 200, result)
}

func (s *server) publish(w http.ResponseWriter, r *http.Request) {
	defer func() {
		if r.MultipartForm != nil {
			_ = r.MultipartForm.RemoveAll()
		}
	}()
	b, _, ok := upload(w, r, 0x640000)
	if !ok {
		return
	}
	var m manifest
	target := r.PostFormValue("target")
	if (target != "latest" && target != "beta") || json.Unmarshal([]byte(r.PostFormValue("manifest")), &m) != nil || !m.matches(b) {
		fail(w, 400, "Invalid channel, signature or X4 image")
		return
	}
	s.releases.Lock()
	defer s.releases.Unlock()
	dir := filepath.Join(s.ota, x4ID)
	archive := func(v manifest) string { return filepath.Join(dir, "history", fmt.Sprintf("%d.json", v.Release)) }
	// Validate against all existing manifests before mutating any file on disk.
	var toArchive []manifest
	for _, path := range []string{filepath.Join(dir, "latest.json"), filepath.Join(dir, "beta.json"), archive(m)} {
		prev, err := readManifest(path)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			internalError(w, err)
			return
		}
		if m.Version != "" && prev.Version != "" && prev.Release != m.Release &&
			((m.Release > prev.Release) != (versionNumber(m.Version) > versionNumber(prev.Version)) || m.Version == prev.Version) {
			fail(w, 409, "X4 版本顺序与 OTA 序号不一致")
			return
		}
		if (prev.Release == m.Release && prev.Hash != m.Hash) || (filepath.Base(path) == target+".json" && prev.Release >= m.Release) {
			fail(w, 409, "Release number already used or older")
			return
		}
		toArchive = append(toArchive, prev)
	}
	if m.Version != "" && !s.claimVersion(w, x4ID, m.Version, m.Hash) {
		return
	}
	for _, prev := range toArchive {
		if err := putJSON(archive(prev), prev); err != nil {
			internalError(w, err)
			return
		}
	}
	// Switching the pointer is the last step. In-flight downloads use immutable hashes.
	if err := atomic(filepath.Join(dir, m.Hash+".bin"), b); err != nil {
		internalError(w, err)
		return
	}
	if err := putJSON(archive(m), m); err != nil {
		internalError(w, err)
		return
	}
	if err := putJSON(filepath.Join(dir, target+".json"), m); err != nil {
		internalError(w, err)
		return
	}
	respond(w, 200, m)
}

func (s *server) waveInfo(w http.ResponseWriter, r *http.Request) {
	s.releases.RLock()
	defer s.releases.RUnlock()
	var m object
	raw, err := os.ReadFile(filepath.Join(s.ota, "meta.json"))
	st, e := os.Stat(filepath.Join(s.ota, "firmware.bin"))
	if err != nil || e != nil || json.Unmarshal(raw, &m) != nil || m == nil {
		respond(w, 200, object{"available": false})
		return
	}
	m["available"] = true
	m["size"] = st.Size()
	m["url"] = "/api/v1/ota/firmware.bin"
	respond(w, 200, m)
}

func (s *server) waveDownload(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Disposition", `attachment; filename="epaper_hub_ota.bin"`)
	serveImage(w, r, filepath.Join(s.ota, "firmware.bin"))
}

func (s *server) waveUpload(w http.ResponseWriter, r *http.Request) {
	defer func() {
		if r.MultipartForm != nil {
			_ = r.MultipartForm.RemoveAll()
		}
	}()
	b, name, ok := upload(w, r, 0x1f0000)
	if !ok {
		return
	}
	if b[12] != 9 || b[13] != 0 {
		fail(w, 400, "Expected ESP32-S3 image")
		return
	}
	ver := imageVersion(b)
	supplied := strings.TrimSpace(r.PostFormValue("version"))
	if !firmwareVersion.MatchString(ver) || (supplied != "" && "v"+strings.TrimPrefix(supplied, "v") != ver) {
		fail(w, 400, "微雪镜像版本、项目名或文件摘要不匹配")
		return
	}
	notes := strings.TrimSpace(r.PostFormValue("notes"))
	if len(ver) > 64 || len([]rune(notes)) > 160 {
		fail(w, 400, "Version or notes too long")
		return
	}
	m := object{"version": ver, "size": len(b), "sha256": digest(b), "filename": name, "notes": notes, "uploaded_at": time.Now().Unix()}
	s.releases.Lock()
	defer s.releases.Unlock()
	var previous struct{ Version string }
	raw, err := os.ReadFile(filepath.Join(s.ota, "meta.json"))
	if err == nil {
		if err = json.Unmarshal(raw, &previous); err != nil {
			internalError(w, err)
			return
		}
		if versionNumber(previous.Version) >= versionNumber(ver) {
			fail(w, 409, "微雪版本必须高于当前稳定版")
			return
		}
	} else if !errors.Is(err, os.ErrNotExist) {
		internalError(w, err)
		return
	}
	if !s.claimVersion(w, waveID, ver, digest(b)) {
		return
	}
	if err := atomic(filepath.Join(s.ota, "firmware.bin"), b); err != nil {
		internalError(w, err)
		return
	}
	if err := putJSON(filepath.Join(s.ota, "meta.json"), m); err != nil {
		internalError(w, err)
		return
	}
	m["ok"] = true
	m["available"] = true
	respond(w, 200, m)
}

func (s *server) waveDelete(w http.ResponseWriter, r *http.Request) {
	s.releases.Lock()
	defer s.releases.Unlock()
	for _, name := range []string{"meta.json", "firmware.bin"} {
		if err := os.Remove(filepath.Join(s.ota, name)); err != nil && !errors.Is(err, os.ErrNotExist) {
			internalError(w, err)
			return
		}
	}
	respond(w, 200, object{"ok": true})
}
