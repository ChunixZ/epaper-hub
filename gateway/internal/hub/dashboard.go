package hub

import (
	"database/sql"
	"encoding/json"
	"errors"
	"net/http"
	"strings"
)

var defaultMenuOrder = [...]string{"brief", "dashboard", "calendar", "mijia", "words", "photos"}

type menuConfig struct {
	Order    []string `json:"order"`
	Hidden   []string `json:"hidden"`
	Selected string   `json:"selected"`
}

func defaultMenu() *menuConfig {
	return &menuConfig{
		Order: append([]string(nil), defaultMenuOrder[:]...), Hidden: []string{}, Selected: defaultMenuOrder[0],
	}
}

func (m *menuConfig) valid() bool {
	if len(m.Order) != len(defaultMenuOrder) || m.Hidden == nil {
		return false
	}
	ordered := make(map[string]bool, len(defaultMenuOrder))
	for _, item := range defaultMenuOrder {
		ordered[item] = false
	}
	for _, item := range m.Order {
		if seen, ok := ordered[item]; !ok || seen {
			return false
		}
		ordered[item] = true
	}
	hidden := make(map[string]bool, len(defaultMenuOrder))
	for _, item := range m.Hidden {
		if !ordered[item] || hidden[item] {
			return false
		}
		hidden[item] = true
	}
	return ordered[m.Selected] && !hidden[m.Selected]
}

type dashboardConfig struct {
	Menu    *menuConfig `json:"menu"`
	Note    string      `json:"note"`
	Push    bool        `json:"push"`
	Weather *bool       `json:"weather"`
	Refresh *bool       `json:"refresh_on_open"`
	Order   []int64     `json:"order"`
	Hidden  []int64     `json:"hidden"`
}

type hostChoice struct {
	ID   int64  `json:"id"`
	Name string `json:"name"`
}

type rowQuerier interface {
	Query(query string, args ...any) (*sql.Rows, error)
	QueryRow(query string, args ...any) *sql.Row
}

// Only offer hosts that are already eligible for e-paper. Never return credentials.
func hostChoices(q rowQuerier) ([]hostChoice, error) {
	rows, err := q.Query("SELECT id,name FROM lan_hosts WHERE show_on_epd=1 ORDER BY sort_order,id")
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	hosts := []hostChoice{}
	for rows.Next() {
		var h hostChoice
		if err = rows.Scan(&h.ID, &h.Name); err != nil {
			return nil, err
		}
		hosts = append(hosts, h)
	}
	return hosts, rows.Err()
}

func loadDashboardConfig(q rowQuerier, key string) (dashboardConfig, error) {
	yes, no := true, false
	stored := dashboardConfig{Menu: defaultMenu(), Push: true, Weather: &yes, Refresh: &no,
		Order: []int64{}, Hidden: []int64{}}
	var raw string
	err := q.QueryRow("SELECT v FROM kv_settings WHERE k=?", key).Scan(&raw)
	if err == nil {
		if err = json.Unmarshal([]byte(raw), &stored); err != nil {
			return stored, err
		}
	} else if !errors.Is(err, sql.ErrNoRows) {
		return stored, err
	}
	if stored.Menu == nil || !stored.Menu.valid() {
		stored.Menu = defaultMenu()
	}
	return stored, nil
}

func (s *server) dashboard(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("reader")
	suffix, prefixed := strings.CutPrefix(id, x4ID+":")
	if id != x4ID && (!prefixed || !x4Suffix.MatchString(suffix)) {
		fail(w, 404, "无效的 X4 设备")
		return
	}
	cfg := dashboardConfig{Push: true}
	write := r.Method == "PUT"
	if write && !decode(w, r, &cfg) {
		return
	}
	cfg.Note = strings.Join(strings.Fields(cfg.Note), " ")
	if len([]rune(cfg.Note)) > 32 {
		fail(w, 422, "便签最多 32 个字")
		return
	}
	key := "x4_dashboard:" + id
	if cfg.Menu != nil && !cfg.Menu.valid() {
		fail(w, 422, "菜单顺序必须包含全部六项，默认选中项必须可见")
		return
	}
	var hosts []hostChoice
	missing := errors.New("未登记的 X4")
	invalid := errors.New("主机选择已失效或配置不完整，请重新加载")
	if !write {
		devices, err := s.readDevices()
		if err != nil {
			internalError(w, err)
			return
		}
		if index(active(devices), id) < 0 {
			fail(w, 404, missing.Error())
			return
		}
		hosts, err = hostChoices(s.db)
		if err != nil {
			internalError(w, err)
			return
		}
		cfg, err = loadDashboardConfig(s.db, key)
		if err != nil {
			internalError(w, err)
			return
		}
		respond(w, 200, object{"config": cfg, "hosts": hosts})
		return
	}
	_, err := s.withRegistry(func(tx *sql.Tx, devices *[]object) error {
		if index(active(*devices), id) < 0 {
			return missing
		}
		var err error
		if hosts, err = hostChoices(tx); err != nil {
			return err
		}
		stored, err := loadDashboardConfig(tx, key)
		if err != nil {
			return err
		}
		// Older admin clients save only the dashboard fields.
		if cfg.Menu == nil {
			cfg.Menu = stored.Menu
		}
		if cfg.Weather == nil || cfg.Refresh == nil || cfg.Order == nil || cfg.Hidden == nil {
			return invalid
		}
		allowed := make(map[int64]bool, len(hosts))
		for _, host := range hosts {
			allowed[host.ID] = true
		}
		for _, group := range [][]int64{cfg.Order, cfg.Hidden} {
			seen := map[int64]bool{}
			for _, id := range group {
				if !allowed[id] || seen[id] {
					return invalid
				}
				seen[id] = true
			}
		}
		b, err := json.Marshal(cfg)
		if err != nil {
			return err
		}
		_, err = tx.Exec("INSERT INTO kv_settings(k,v) VALUES(?,?) ON CONFLICT(k) DO UPDATE SET v=excluded.v", key, string(b))
		return err
	}, false)
	switch err {
	case missing:
		fail(w, 404, err.Error())
	case invalid:
		fail(w, 422, err.Error())
	case nil:
		if write {
			s.push.onSave(id)
		}
		respond(w, 200, object{"config": cfg, "hosts": hosts})
	default:
		internalError(w, err)
	}
}
