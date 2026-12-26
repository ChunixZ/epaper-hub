package hub

import (
	"database/sql"
	"errors"
	"io"
	"net/http"
	"strings"
	"unicode/utf8"
)

func active(ds []object) []object {
	out := make([]object, 0, len(ds))
	for _, d := range ds {
		if d["removed"] != true {
			out = append(out, d)
		}
	}
	return out
}

func (s *server) profile(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	restore := r.Method == "POST"
	var input struct{ Name, Room, Group string }
	if !restore {
		if !decode(w, r, &input) {
			return
		}
		input.Name = strings.TrimSpace(input.Name)
		input.Room = strings.TrimSpace(input.Room)
		input.Group = strings.TrimSpace(input.Group)
		if input.Name == "" || utf8.RuneCountInString(input.Name) > 48 || utf8.RuneCountInString(input.Room) > 32 || utf8.RuneCountInString(input.Group) > 32 {
			fail(w, 422, "请输入设备名称并检查长度")
			return
		}
	}
	_, err := s.devices(func(_ *sql.Tx, ds *[]object) error {
		i := index(*ds, id)
		if i < 0 || ((*ds)[i]["removed"] == true) != restore {
			return sql.ErrNoRows
		}
		d := (*ds)[i]
		if restore {
			delete(d, "removed")
		} else {
			d["name"], d["room"], d["group"] = input.Name, input.Room, input.Group
		}
		return nil
	})
	if errors.Is(err, sql.ErrNoRows) {
		fail(w, 404, "设备状态已变化，请刷新")
		return
	}
	if err != nil {
		internalError(w, err)
		return
	}
	respond(w, 200, object{"ok": true})
}

// Block requests that carry a removed ID after verifying device credentials,
// keeping its configuration available for an explicit admin restore.
func (s *server) checkReader(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("X-Device-Id") != "" && (r.URL.Path == "/api/v1/kiosk/snapshot" || strings.HasPrefix(r.URL.Path, "/api/v1/x4/") || strings.HasPrefix(r.URL.Path, "/api/v1/ota/xteink-x4/")) {
			ds, err := s.devices(nil)
			if err != nil {
				internalError(w, err)
				return
			}
			if i := index(ds, pushID(r)); i >= 0 && ds[i]["removed"] == true {
				// Authenticate first so unauthenticated probes get 401 instead of
				// learning whether a device ID was previously registered and removed.
				check, _ := http.NewRequestWithContext(r.Context(), "GET", "http://worker/internal/device", nil)
				if v := r.Header.Get("X-Device-Token"); v != "" {
					check.Header.Set("X-Device-Token", v)
				}
				check.Header.Set("X-Device-Id", r.Header.Get("X-Device-Id"))
				resp, err := s.auth.Do(check)
				if err != nil {
					fail(w, 503, "Worker unavailable")
					return
				}
				io.Copy(io.Discard, resp.Body)
				resp.Body.Close()
				if resp.StatusCode != 200 {
					fail(w, resp.StatusCode, "Authentication failed")
					return
				}
				fail(w, 403, "设备已移除，请在设备管理中恢复")
				return
			}
		}
		next.ServeHTTP(w, r)
	})
}
