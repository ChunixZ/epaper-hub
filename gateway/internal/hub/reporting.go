package hub

import (
	"database/sql"
	"encoding/json"
	"errors"
	"net/http"
)

const (
	defaultReportMinutes  = 60
	defaultQuietStartHour = 0
	defaultQuietEndHour   = 7
)

type reportingConfig struct {
	Minutes        int  `json:"interval_minutes"`
	QuietEnabled   bool `json:"quiet_enabled"`
	QuietStartHour int  `json:"quiet_start_hour"`
	QuietEndHour   int  `json:"quiet_end_hour"`
	LowBatBackoff  bool `json:"low_bat_backoff"`
}

func defaultReportingConfig() reportingConfig {
	return reportingConfig{
		Minutes:        defaultReportMinutes,
		QuietEnabled:   false,
		QuietStartHour: defaultQuietStartHour,
		QuietEndHour:   defaultQuietEndHour,
		LowBatBackoff:  true,
	}
}

func validReportMinutes(value int) bool {
	switch value {
	case 0, 15, 30, 60, 120, 360, 1440:
		return true
	}
	return false
}

func validHour(h int) bool {
	return h >= 0 && h <= 23
}

func loadReportingConfig(q rowQuerier, id string) (reportingConfig, error) {
	cfg := defaultReportingConfig()
	var raw string
	err := q.QueryRow("SELECT v FROM kv_settings WHERE k=?", "reporting:"+id).Scan(&raw)
	if errors.Is(err, sql.ErrNoRows) {
		return cfg, nil
	}
	if err != nil {
		return cfg, err
	}
	var stored struct {
		Minutes        *int  `json:"interval_minutes"`
		QuietEnabled   *bool `json:"quiet_enabled"`
		QuietStartHour *int  `json:"quiet_start_hour"`
		QuietEndHour   *int  `json:"quiet_end_hour"`
		LowBatBackoff  *bool `json:"low_bat_backoff"`
	}
	if err = json.Unmarshal([]byte(raw), &stored); err != nil {
		return cfg, err
	}
	if stored.Minutes != nil && validReportMinutes(*stored.Minutes) {
		cfg.Minutes = *stored.Minutes
	}
	if stored.QuietEnabled != nil {
		cfg.QuietEnabled = *stored.QuietEnabled
	}
	if stored.QuietStartHour != nil && validHour(*stored.QuietStartHour) {
		cfg.QuietStartHour = *stored.QuietStartHour
	}
	if stored.QuietEndHour != nil && validHour(*stored.QuietEndHour) {
		cfg.QuietEndHour = *stored.QuietEndHour
	}
	if stored.LowBatBackoff != nil {
		cfg.LowBatBackoff = *stored.LowBatBackoff
	}
	if cfg.QuietEnabled && cfg.QuietStartHour == cfg.QuietEndHour {
		cfg.QuietEnabled = false
	}
	return cfg, nil
}

func reportingPayload(cfg reportingConfig, device object) object {
	return object{
		"interval_minutes":         cfg.Minutes,
		"quiet_enabled":            cfg.QuietEnabled,
		"quiet_start_hour":         cfg.QuietStartHour,
		"quiet_end_hour":           cfg.QuietEndHour,
		"low_bat_backoff":          cfg.LowBatBackoff,
		"applied_interval_minutes": device["report_interval_minutes"],
		"supported":                device["reporting_supported"] == true,
		"last_report":              device["status_report_ts"],
	}
}

func (s *server) reporting(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if id != waveID {
		fail(w, 404, "不支持该设备的状态上报设置")
		return
	}
	var input struct {
		Minutes        *int  `json:"interval_minutes"`
		QuietEnabled   *bool `json:"quiet_enabled"`
		QuietStartHour *int  `json:"quiet_start_hour"`
		QuietEndHour   *int  `json:"quiet_end_hour"`
		LowBatBackoff  *bool `json:"low_bat_backoff"`
	}
	write := r.Method == "PUT"
	if write && !decode(w, r, &input) {
		return
	}
	if write && (input.Minutes == nil || !validReportMinutes(*input.Minutes)) {
		fail(w, 422, "上报周期须为关闭、15、30、60、120、360 或 1440 分钟")
		return
	}
	if write && input.QuietStartHour != nil && !validHour(*input.QuietStartHour) {
		fail(w, 422, "静默开始小时须为 0 至 23")
		return
	}
	if write && input.QuietEndHour != nil && !validHour(*input.QuietEndHour) {
		fail(w, 422, "静默结束小时须为 0 至 23")
		return
	}
	missing := errors.New("未登记或已移除的设备")
	badQuiet := errors.New("开启夜间静默时开始与结束小时不能相同")
	if !write {
		devices, err := s.readDevices()
		if err != nil {
			internalError(w, err)
			return
		}
		act := active(devices)
		i := index(act, id)
		if i < 0 {
			fail(w, 404, missing.Error())
			return
		}
		cfg, err := loadReportingConfig(s.db, id)
		if err != nil {
			internalError(w, err)
			return
		}
		respond(w, 200, reportingPayload(cfg, act[i]))
		return
	}
	var result object
	_, err := s.withRegistry(func(tx *sql.Tx, devices *[]object) error {
		act := active(*devices)
		i := index(act, id)
		if i < 0 {
			return missing
		}
		cfg, err := loadReportingConfig(tx, id)
		if err != nil {
			return err
		}
		cfg.Minutes = *input.Minutes
		if input.QuietEnabled != nil {
			cfg.QuietEnabled = *input.QuietEnabled
		}
		if input.QuietStartHour != nil {
			cfg.QuietStartHour = *input.QuietStartHour
		}
		if input.QuietEndHour != nil {
			cfg.QuietEndHour = *input.QuietEndHour
		}
		if input.LowBatBackoff != nil {
			cfg.LowBatBackoff = *input.LowBatBackoff
		}
		if cfg.QuietEnabled && cfg.QuietStartHour == cfg.QuietEndHour {
			return badQuiet
		}
		raw, _ := json.Marshal(cfg)
		if _, err := tx.Exec("INSERT INTO kv_settings(k,v) VALUES(?,?) ON CONFLICT(k) DO UPDATE SET v=excluded.v", "reporting:"+id, string(raw)); err != nil {
			return err
		}
		result = reportingPayload(cfg, act[i])
		return nil
	}, false)
	if err == missing {
		fail(w, 404, err.Error())
	} else if err == badQuiet {
		fail(w, 422, err.Error())
	} else if err != nil {
		internalError(w, err)
	} else {
		respond(w, 200, result)
	}
}
