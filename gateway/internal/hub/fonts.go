package hub

import (
	"crypto/sha256"
	_ "embed"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"time"
)

//go:embed x4fonts.json
var catalogJSON []byte

var (
	parsedCatalogOnce sync.Once
	parsedCatalog     catalog
	parsedCatalogErr  error
)

func loadFontCatalog() (catalog, error) {
	parsedCatalogOnce.Do(func() {
		parsedCatalogErr = json.Unmarshal(catalogJSON, &parsedCatalog)
	})
	if parsedCatalogErr != nil {
		return catalog{}, parsedCatalogErr
	}
	out := catalog{
		Base:     parsedCatalog.Base,
		Families: make([]fontFamily, len(parsedCatalog.Families)),
	}
	for i, fam := range parsedCatalog.Families {
		files := make([]fontFile, len(fam.Files))
		copy(files, fam.Files)
		out.Families[i] = fontFamily{Name: fam.Name, Files: files}
	}
	return out, nil
}

type fontFile struct {
	Name  string `json:"name"`
	Size  int64  `json:"size"`
	SHA   string `json:"sha256"`
	Ready bool   `json:"ready"`
}
type fontFamily struct {
	Name  string     `json:"name"`
	Files []fontFile `json:"files"`
}
type catalog struct {
	Base     string       `json:"baseUrl"`
	Families []fontFamily `json:"families"`
}

func (s *server) fonts(w http.ResponseWriter, r *http.Request) {
	c, err := loadFontCatalog()
	if err != nil {
		internalError(w, err)
		return
	}
	name := r.PathValue("file")
	for _, family := range c.Families {
		for i, f := range family.Files {
			path := filepath.Join(s.fontDir, f.Name)
			st, err := os.Lstat(path)
			ready := err == nil && st.Mode().IsRegular() && st.Size() == f.Size
			family.Files[i].Ready = ready
			if f.Name == name && ready {
				w.Header().Set("Content-Type", "application/octet-stream")
				w.Header().Set("Content-Disposition", "attachment; filename="+f.Name)
				http.ServeFile(w, r, path)
				return
			}
		}
		if family.Name == r.PathValue("family") && r.Method == "POST" {
			if !s.fontLock.TryLock() {
				fail(w, 409, "正在缓存字体，请稍后再试")
				return
			}
			defer s.fontLock.Unlock()
			for _, f := range family.Files {
				if err := s.cacheFont(r, c.Base, f); err != nil {
					fail(w, 502, "字体获取或校验失败，请检查网关网络后重试")
					return
				}
			}
			respond(w, 200, object{"ok": true})
			return
		}
	}
	if name != "" || r.Method == "POST" {
		http.NotFound(w, r)
		return
	}
	respond(w, 200, c)
}

func (s *server) cacheFont(r *http.Request, base string, f fontFile) error {
	if err := os.MkdirAll(s.fontDir, 0755); err != nil {
		return err
	}
	req, err := http.NewRequestWithContext(r.Context(), "GET", base+f.Name, nil)
	if err != nil {
		return err
	}
	client := http.Client{Timeout: 3 * time.Minute}
	resp, err := client.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return fmt.Errorf("font source %d", resp.StatusCode)
	}
	tmp, err := os.CreateTemp(s.fontDir, ".download-*")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	hash := sha256.New()
	n, err := io.Copy(io.MultiWriter(tmp, hash), io.LimitReader(resp.Body, f.Size+1))
	if err == nil {
		err = tmp.Sync()
	}
	closeErr := tmp.Close()
	if err != nil || closeErr != nil || n != f.Size || fmt.Sprintf("%x", hash.Sum(nil)) != f.SHA {
		return fmt.Errorf("font validation failed")
	}
	return os.Rename(tmp.Name(), filepath.Join(s.fontDir, f.Name))
}
