package hub

import (
	"database/sql"
	"encoding/json"
	"errors"
	"net/http"
)

const defaultReportMinutes = 60

func validReportMinutes(value int) bool {
	switch value {
	case 0, 15, 30, 60, 120, 360, 1440:
		return true
	}
	return false
}

func reportMinutes(q rowQuerier, id string) (int, error) {
	var raw string
	err := q.QueryRow("SELECT v FROM kv_settings WHERE k=?", "reporting:"+id).Scan(&raw)
	if errors.Is(err, sql.ErrNoRows) {
		return defaultReportMinutes, nil
	}
	if err != nil {
		return 0, err
	}
	var value struct {
		Minutes *int `json:"interval_minutes"`
	}
	if err = json.Unmarshal([]byte(raw), &value); err != nil {
		return 0, err
	}
	if value.Minutes == nil || !validReportMinutes(*value.Minutes) {
		return defaultReportMinutes, nil
	}
	return *value.Minutes, nil
}

func (s *server) reporting(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if id != waveID {
		fail(w, 404, "不支持该设备的状态上报设置")
		return
	}
	var input struct {
		Minutes *int `json:"interval_minutes"`
	}
	write := r.Method == "PUT"
	if write && !decode(w, r, &input) {
		return
	}
	if write && (input.Minutes == nil || !validReportMinutes(*input.Minutes)) {
		fail(w, 422, "上报周期须为关闭、15、30、60、120、360 或 1440 分钟")
		return
	}
	missing := errors.New("未登记或已移除的设备")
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
		minutes, err := reportMinutes(s.db, id)
		if err != nil {
			internalError(w, err)
			return
		}
		device := act[i]
		respond(w, 200, object{
			"interval_minutes":         minutes,
			"applied_interval_minutes": device["report_interval_minutes"],
			"supported":                device["reporting_supported"] == true,
			"last_report":              device["status_report_ts"],
		})
		return
	}
	var result object
	_, err := s.withRegistry(func(tx *sql.Tx, devices *[]object) error {
		act := active(*devices)
		i := index(act, id)
		if i < 0 {
			return missing
		}
		device := act[i]
		minutes := *input.Minutes
		raw, _ := json.Marshal(object{"interval_minutes": minutes})
		if _, err := tx.Exec("INSERT INTO kv_settings(k,v) VALUES(?,?) ON CONFLICT(k) DO UPDATE SET v=excluded.v", "reporting:"+id, string(raw)); err != nil {
			return err
		}
		result = object{"interval_minutes": minutes, "applied_interval_minutes": device["report_interval_minutes"],
			"supported": device["reporting_supported"] == true, "last_report": device["status_report_ts"]}
		return nil
	}, false)
	if err == missing {
		fail(w, 404, err.Error())
	} else if err != nil {
		internalError(w, err)
	} else {
		respond(w, 200, result)
	}
}
