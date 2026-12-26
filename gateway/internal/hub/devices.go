package hub

import (
	"crypto/rand"
	"database/sql"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

const waveID = "esp32-s3-epaper-154"
const x4ID = "xteink-x4"

var x4Suffix = regexp.MustCompile(`^[a-zA-Z0-9_-]{1,32}$`)

func index(devices []object, id string) int {
	return slices.IndexFunc(devices, func(d object) bool { return d["id"] == id })
}

// Leave unrecognised registration fields intact across client upgrades.
func (s *server) devices(edit func(*sql.Tx, *[]object) error) ([]object, error) {
	return s.withRegistry(edit, edit != nil)
}

func (s *server) withRegistry(edit func(*sql.Tx, *[]object) error, saveRegistry bool) ([]object, error) {
	tx, err := s.db.Begin()
	if err != nil {
		return nil, err
	}
	defer tx.Rollback()
	var raw string
	var devices []object
	err = tx.QueryRow("SELECT v FROM kv_settings WHERE k='devices'").Scan(&raw)
	if err == nil {
		if err = json.Unmarshal([]byte(raw), &devices); err != nil {
			return nil, err
		}
	} else if !errors.Is(err, sql.ErrNoRows) {
		return nil, err
	}
	if len(devices) == 0 {
		devices = []object{
			{"id": waveID, "name": "Waveshare 1.54", "kind": "epaper", "width": 200, "height": 200, "color_mode": "1bit", "theme": "light", "last_seen": 0},
			{"id": "web-kiosk", "name": "Web 全屏看板", "kind": "web", "width": 1280, "height": 800, "color_mode": "rgb", "theme": "dark", "last_seen": 0},
		}
	}
	if index(devices, x4ID) < 0 {
		devices = append(devices, object{"id": x4ID, "name": "Xteink X4", "kind": "epaper", "width": 480, "height": 800, "color_mode": "1bit", "theme": "light", "last_seen": 0})
	}
	if edit != nil {
		if err = edit(tx, &devices); err != nil {
			return nil, err
		}
	}
	if saveRegistry {
		b, err := json.Marshal(devices)
		if err != nil {
			return nil, err
		}
		if _, err = tx.Exec("INSERT INTO kv_settings(k,v) VALUES('devices',?) ON CONFLICT(k) DO UPDATE SET v=excluded.v", string(b)); err != nil {
			return nil, err
		}
	}
	return devices, tx.Commit()
}

func (s *server) list(w http.ResponseWriter, r *http.Request) {
	ds, err := s.devices(nil)
	if err != nil {
		internalError(w, err)
		return
	}
	removed := []object{}
	for _, d := range ds {
		if d["removed"] == true {
			removed = append(removed, d)
		}
	}
	respond(w, 200, object{"devices": active(ds), "removed": removed, "device_token": r.Context().Value(registryTokenKey{})})
}

func decode(w http.ResponseWriter, r *http.Request, dst any) bool {
	b, err := io.ReadAll(http.MaxBytesReader(w, r.Body, 65536))
	if err != nil || json.Unmarshal(b, dst) != nil || strings.TrimSpace(string(b)) == "null" {
		fail(w, 422, "Invalid request")
		return false
	}
	return true
}

func (s *server) register(w http.ResponseWriter, r *http.Request) {
	var input struct {
		ID, Name, Kind, Theme string
		Width, Height         int
		Color                 string `json:"color_mode"`
	}
	input.Width = 400
	input.Height = 300
	input.Kind = "epaper"
	input.Color = "1bit"
	input.Theme = "light"
	if !decode(w, r, &input) {
		return
	}
	id := strings.TrimSpace(input.ID)
	if id == "" {
		id = "screen-" + rand.Text()[:12]
	}
	if strings.ContainsAny(id, "/\\") || len(id) > 128 {
		fail(w, 422, "Invalid device ID")
		return
	}
	name := strings.TrimSpace(input.Name)
	if name == "" {
		name = id
	}
	entry := object{"id": id, "name": name, "width": max(128, min(input.Width, 1920)), "height": max(128, min(input.Height, 1920)), "kind": input.Kind, "color_mode": input.Color, "theme": input.Theme}
	ds, err := s.devices(func(_ *sql.Tx, ds *[]object) error {
		if i := index(*ds, id); i >= 0 {
			for k, v := range entry {
				(*ds)[i][k] = v
			}
			entry = (*ds)[i]
		} else {
			entry["last_seen"] = 0
			*ds = append(*ds, entry)
		}
		return nil
	})
	if err != nil {
		internalError(w, err)
		return
	}
	respond(w, 200, object{"ok": true, "devices": active(ds), "device": entry})
}

func (s *server) remove(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if id == waveID || id == x4ID || id == "web-kiosk" {
		fail(w, 409, "Built-in device")
		return
	}
	ds, err := s.devices(func(_ *sql.Tx, ds *[]object) error {
		if i := index(*ds, id); i >= 0 {
			if strings.HasPrefix(id, x4ID+":") {
				(*ds)[i]["removed"] = true
			} else {
				*ds = slices.Delete(*ds, i, i+1)
			}
		}
		return nil
	})
	if err != nil {
		internalError(w, err)
		return
	}
	s.push.Lock()
	if d := s.push.readers[id]; d != nil {
		if d.stream != nil {
			close(d.stream.stop)
			d.stream = nil
		}
		delete(s.push.readers, id)
	}
	s.push.Unlock()
	respond(w, 200, object{"ok": true, "devices": active(ds)})
}

func (s *server) telemetry(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Temp           *float64 `json:"temp_c"`
		Hum            *float64 `json:"hum_pct"`
		Volts          *float64 `json:"bat_v"`
		Battery        *int     `json:"bat_pct"`
		USB            *bool    `json:"usb_powered"`
		Mode           string
		Version        string `json:"fw_ver"`
		Wdt            *int
		Heap           *int `json:"heap_kb"`
		ReportInterval *int `json:"report_interval_minutes"`
	}
	if !decode(w, r, &in) {
		return
	}
	if in.ReportInterval != nil && !validReportMinutes(*in.ReportInterval) {
		fail(w, 422, "无效的状态上报周期")
		return
	}
	id := r.URL.Query().Get("device_id")
	if id == "" {
		id = waveID
	}
	if in.ReportInterval != nil && id != waveID {
		fail(w, 422, "仅微雪支持状态上报周期")
		return
	}
	ts := time.Now().Unix()
	_, err := s.devices(func(tx *sql.Tx, ds *[]object) error {
		if i := index(*ds, id); i >= 0 {
			d := (*ds)[i]
			d["last_seen"] = ts
			if in.ReportInterval != nil {
				d["reporting_supported"] = true
				d["report_interval_minutes"] = *in.ReportInterval
				d["status_report_ts"] = ts
			} else if id == waveID {
				// A downgraded/older firmware must not inherit a previous confirmation.
				d["reporting_supported"] = false
				delete(d, "report_interval_minutes")
			}
			if in.Version != "" {
				d["fw_ver"] = in.Version
			}
			if in.Battery != nil {
				d["bat_pct"] = *in.Battery
			}
			if in.USB != nil {
				d["usb_powered"] = *in.USB
			} else {
				delete(d, "usb_powered")
			}
			d["mode"] = in.Mode
			if in.Wdt != nil {
				d["wdt_count"] = *in.Wdt
			}
			if in.Heap != nil {
				d["heap_kb"] = *in.Heap
			}
		}
		_, err := tx.Exec("INSERT INTO telemetry(ts,temp_c,hum_pct,bat_v,bat_pct,mode,usb_powered) VALUES (?,?,?,?,?,?,?)", ts, in.Temp, in.Hum, in.Volts, in.Battery, in.Mode, in.USB)
		return err
	})
	if err != nil {
		internalError(w, err)
		return
	}
	respond(w, 200, object{"ok": true, "ts": ts})
}

// Record only authenticated, successful snapshot requests. Older clients
// send no headers, so never infer an installed release from an OTA download.
func (s *server) recordRefresh(res *http.Response) error {
	r := res.Request
	if r.Method != "GET" || r.URL.Path != "/api/v1/kiosk/snapshot" || res.StatusCode != 200 || r.Header.Get("X-Device-Model") != x4ID {
		return nil
	}
	n, err := strconv.ParseInt(r.Header.Get("X-Firmware-Release"), 10, 32)
	if err != nil || n < 1 {
		return nil
	}
	suffix := r.Header.Get("X-Device-Id")
	id := x4ID
	if suffix != "" {
		if !x4Suffix.MatchString(suffix) {
			return nil
		}
		id += ":" + suffix
	}
	_, err = s.devices(func(_ *sql.Tx, ds *[]object) error {
		i := index(*ds, id)
		if i < 0 {
			// Bound automatic registrations, never overwrite the default reader.
			count := 0
			for _, d := range *ds {
				key, _ := d["id"].(string)
				if strings.HasPrefix(key, x4ID+":") {
					count++
				}
			}
			if count >= 32 {
				return nil
			}
			i = len(*ds)
			*ds = append(*ds, object{"id": id, "name": "X4 · " + suffix, "kind": "epaper", "width": 480, "height": 800, "color_mode": "1bit", "theme": "light"})
		}
		d := (*ds)[i]
		if d["removed"] == true {
			return nil
		}
		d["model"] = x4ID
		delete(d, "bat_pct")
		d["last_seen"] = time.Now().Unix()
		d["fw_release"] = n
		d["fw_ver"] = "r" + strconv.FormatInt(n, 10)
		if v := r.Header.Get("X-Firmware-Version"); n >= 4 && firmwareVersion.MatchString(v) {
			d["fw_ver"] = v
		}
		if bat, err := strconv.Atoi(r.Header.Get("X-Battery-Percent")); err == nil && bat >= 0 && bat <= 100 {
			d["bat_pct"] = bat
		}
		return nil
	})
	if err != nil {
		log.Printf("X4 telemetry: %v", err)
	}
	return nil
}

// Reader status for paired clients. Never expose registry secrets or arbitrary metadata.
func (s *server) readers(w http.ResponseWriter, r *http.Request) {
	ds, err := s.devices(nil)
	if err != nil {
		internalError(w, err)
		return
	}
	readers := []object{}
	for _, d := range active(ds) {
		id, _ := d["id"].(string)
		if id == x4ID || strings.HasPrefix(id, x4ID+":") {
			readers = append(readers, object{"id": id, "name": d["name"], "last_seen": d["last_seen"], "fw_ver": d["fw_ver"], "fw_release": d["fw_release"], "bat_pct": d["bat_pct"]})
		}
	}
	respond(w, 200, object{"devices": readers})
}
