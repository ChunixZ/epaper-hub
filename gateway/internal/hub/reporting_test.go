package hub

import (
	"database/sql"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	_ "modernc.org/sqlite"
)

type reportingAuth struct{}

func (reportingAuth) RoundTrip(r *http.Request) (*http.Response, error) {
	code := 200
	if r.Header.Get("X-Device-Token") != "paired" {
		code = 401
	}
	return &http.Response{StatusCode: code, Header: http.Header{}, Body: io.NopCloser(strings.NewReader("{}")), Request: r}, nil
}

func TestStatusReporting(t *testing.T) {
	db, err := sql.Open("sqlite", ":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	db.SetMaxOpenConns(1)
	for _, statement := range []string{
		"CREATE TABLE kv_settings (k TEXT PRIMARY KEY, v TEXT NOT NULL)",
		"CREATE TABLE telemetry (ts INTEGER, temp_c REAL, hum_pct REAL, bat_v REAL, bat_pct INTEGER, mode TEXT, usb_powered INTEGER)",
	} {
		if _, err := db.Exec(statement); err != nil {
			t.Fatal(err)
		}
	}
	handler := New(db, t.TempDir(), reportingAuth{})
	path := "/api/v1/devices/" + waveID + "/reporting"
	request := func(method, target, body, token string, want int) object {
		t.Helper()
		r := httptest.NewRequest(method, target, strings.NewReader(body))
		r.Header.Set("X-Device-Token", token)
		w := httptest.NewRecorder()
		handler.ServeHTTP(w, r)
		if w.Code != want {
			t.Fatalf("%s %s: got %d want %d: %s", method, target, w.Code, want, w.Body.String())
		}
		var result object
		if err := json.Unmarshal(w.Body.Bytes(), &result); err != nil {
			t.Fatal(err)
		}
		return result
	}
	request("GET", path, "", "", 401)
	request("PUT", path, `{"interval_minutes":0}`, "", 401)
	initial := request("GET", path, "", "paired", 200)
	if initial["interval_minutes"] != float64(60) || initial["supported"] != false || initial["applied_interval_minutes"] != nil || initial["quiet_enabled"] != false || initial["low_bat_backoff"] != true {
		t.Fatal(initial)
	}
	for _, raw := range []string{
		`{}`, `null`, `{"interval_minutes":null}`, `{"interval_minutes":true}`, `{"interval_minutes":"60"}`,
		`{"interval_minutes":60.5}`, `{"interval_minutes":-1}`, `{"interval_minutes":1}`,
		`{"interval_minutes":60,"quiet_start_hour":24}`, `{"interval_minutes":60,"quiet_end_hour":-1}`,
		`{"interval_minutes":60,"quiet_enabled":true,"quiet_start_hour":7,"quiet_end_hour":7}`,
	} {
		request("PUT", path, raw, "paired", 422)
	}
	savedPower := request("PUT", path, `{"interval_minutes":60,"quiet_enabled":true,"quiet_start_hour":23,"quiet_end_hour":7,"low_bat_backoff":false}`, "paired", 200)
	if savedPower["quiet_enabled"] != true || savedPower["quiet_start_hour"] != float64(23) || savedPower["quiet_end_hour"] != float64(7) || savedPower["low_bat_backoff"] != false {
		t.Fatal("Power-saving config not persisted", savedPower)
	}
	// Saving interval only preserves quiet-hours & low-battery settings for older clients.
	preserved := request("PUT", path, `{"interval_minutes":30}`, "paired", 200)
	if preserved["quiet_enabled"] != true || preserved["quiet_start_hour"] != float64(23) || preserved["low_bat_backoff"] != false {
		t.Fatal("Legacy PUT clobbered power-saving config", preserved)
	}
	for _, raw := range []string{"0", "15", "30", "60", "120", "360", "1440"} {
		request("PUT", path, `{"interval_minutes":`+raw+`}`, "paired", 200)
	}
	for _, id := range []string{x4ID, x4ID + ":desk", "web-kiosk", "missing"} {
		request("PUT", "/api/v1/devices/"+id+"/reporting", `{"interval_minutes":60}`, "paired", 404)
	}
	wanted := request("PUT", path, `{"interval_minutes":120}`, "paired", 200)
	if wanted["supported"] != false || wanted["applied_interval_minutes"] != nil {
		t.Fatal("Saving must not imply device confirmation", wanted)
	}
	request("POST", "/api/v1/telemetry", `{"temp_c":0,"hum_pct":0,"bat_pct":0,"report_interval_minutes":60}`, "paired", 200)
	observed := request("GET", path, "", "paired", 200)
	if observed["supported"] != true || observed["applied_interval_minutes"] != float64(60) || observed["interval_minutes"] != float64(120) || observed["last_report"] == nil {
		t.Fatal(observed)
	}
	request("POST", "/api/v1/telemetry", `{"report_interval_minutes":120}`, "paired", 200)
	observed = request("GET", path, "", "paired", 200)
	if observed["applied_interval_minutes"] != float64(120) {
		t.Fatal(observed)
	}
	request("POST", "/api/v1/telemetry", `{"report_interval_minutes":11}`, "paired", 422)
	request("POST", "/api/v1/telemetry?device_id=xteink-x4", `{"report_interval_minutes":60}`, "paired", 422)
	request("POST", "/api/v1/telemetry", `{"bat_pct":42}`, "paired", 200)
	legacy := request("GET", path, "", "paired", 200)
	if legacy["supported"] != false || legacy["applied_interval_minutes"] != nil {
		t.Fatal("Old firmware must not inherit confirmation", legacy)
	}
	var count int
	if err := db.QueryRow("SELECT COUNT(*) FROM telemetry").Scan(&count); err != nil || count != 3 {
		t.Fatalf("Unexpected telemetry rows: %d, %v", count, err)
	}
}
