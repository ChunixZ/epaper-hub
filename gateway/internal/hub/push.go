package hub

import (
	"bytes"
	"crypto/rand"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"strings"
	"sync"
	"time"
)

// One current snapshot request per reader. Pending work coalesces, and is
// deliberately transient: never replay stale snapshots from disk after restart.
type pushHub struct {
	sync.Mutex
	readers map[string]*pushReader
}

type pushReader struct {
	stream    *subscription
	delivery  string
	state     string
	requested time.Time
	confirmed int64
}

type subscription struct {
	wake chan struct{}
	stop chan struct{}
}

func (p *pushHub) reader(id string) *pushReader {
	if p.readers == nil {
		p.readers = make(map[string]*pushReader)
	}
	if p.readers[id] == nil {
		p.readers[id] = &pushReader{state: "idle"}
	}
	return p.readers[id]
}

func (d *pushReader) expire(now time.Time) {
	if (d.state == "queued" || d.state == "sent") && now.Sub(d.requested) >= 10*time.Minute {
		d.state = "expired"
		d.delivery = ""
	}
}

func (d *pushReader) request() {
	d.requested = time.Now()
	d.delivery = rand.Text()
	d.state = "queued"
	if d.stream != nil {
		select {
		case d.stream.wake <- struct{}{}:
		default:
		}
	}
}

func (p *pushHub) onSave(id string) {
	p.Lock()
	defer p.Unlock()
	if d := p.readers[id]; d != nil && (d.stream != nil || d.state == "sent" || d.state == "queued") {
		d.request()
	}
}

func (p *pushHub) disconnect(id string) {
	p.Lock()
	defer p.Unlock()
	if d := p.readers[id]; d != nil {
		if d.stream != nil {
			close(d.stream.stop)
			d.stream = nil
		}
		delete(p.readers, id)
	}
}

func (p *pushHub) closeAll() {
	p.Lock()
	defer p.Unlock()
	for id, d := range p.readers {
		if d != nil && d.stream != nil {
			close(d.stream.stop)
			d.stream = nil
		}
		delete(p.readers, id)
	}
}

func (s *server) knownReader(id string) bool {
	if id != x4ID && (!strings.HasPrefix(id, x4ID+":") || !x4Suffix.MatchString(strings.TrimPrefix(id, x4ID+":"))) {
		return false
	}
	devices, err := s.devices(nil)
	return err == nil && index(active(devices), id) >= 0
}

func (s *server) pushAdmin(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("reader")
	if !s.knownReader(id) {
		fail(w, 404, "未登记的 X4")
		return
	}
	p := &s.push
	p.Lock()
	d := p.reader(id)
	d.expire(time.Now())
	if r.Method == "POST" {
		d.request()
	}
	state := object{"online": d.stream != nil, "state": d.state, "confirmed_at": d.confirmed}
	p.Unlock()
	respond(w, 200, state)
}

func pushID(r *http.Request) string {
	if suffix := r.Header.Get("X-Device-Id"); suffix != "" {
		return x4ID + ":" + suffix
	}
	return x4ID
}

func (s *server) pushAck(w http.ResponseWriter, r *http.Request) {
	var ack struct{ ID, Result string }
	if !decode(w, r, &ack) {
		return
	}
	if ack.ID == "" || (ack.Result != "applied" && ack.Result != "failed" && ack.Result != "uncached") {
		fail(w, 422, "Invalid acknowledgment")
		return
	}
	p := &s.push
	p.Lock()
	d := p.readers[pushID(r)]
	if d != nil {
		d.expire(time.Now())
	}
	if d == nil || d.delivery != ack.ID || d.state != "sent" {
		p.Unlock()
		fail(w, 409, "Stale acknowledgment")
		return
	}
	d.state = ack.Result
	if d.state != "failed" {
		d.confirmed = time.Now().Unix()
	}
	p.Unlock()
	respond(w, 200, object{"ok": true})
}

// Fetch through the same authenticated worker endpoint as a foreground
// refresh. Do not retain the device token outside this connection.
func (s *server) pushSnapshot(r *http.Request) ([]byte, error) {
	req, err := http.NewRequestWithContext(r.Context(), "GET", "http://worker/api/v1/kiosk/snapshot?view=x4", nil)
	if err != nil {
		return nil, err
	}
	for _, h := range []string{"X-Device-Token", "X-Device-Id"} {
		req.Header.Set(h, r.Header.Get(h))
	}
	res, err := s.pushClient.Do(req)
	if err != nil {
		return nil, err
	}
	defer res.Body.Close()
	if res.StatusCode != 200 {
		return nil, fmt.Errorf("snapshot HTTP %d", res.StatusCode)
	}
	b, err := io.ReadAll(io.LimitReader(res.Body, 24*1024+1))
	if err != nil || len(b) > 24*1024 {
		return nil, fmt.Errorf("invalid snapshot size")
	}
	var buf bytes.Buffer
	if err = json.Compact(&buf, b); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

func (s *server) stream(w http.ResponseWriter, r *http.Request) {
	id := pushID(r)
	if !s.knownReader(id) {
		fail(w, 404, "Unknown reader")
		return
	}
	const interval = 15 * time.Second
	streamTimeout(r.Context(), 3*interval)
	defer streamTimeout(r.Context(), 0)
	control := http.NewResponseController(w)
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("X-Accel-Buffering", "no")
	write := func(frame string) bool {
		_ = control.SetWriteDeadline(time.Now().Add(8 * time.Second))
		defer control.SetWriteDeadline(time.Time{})
		_, err := io.WriteString(w, frame)
		return err == nil && control.Flush() == nil
	}
	if !write(": connected\n\n") {
		return
	}
	sub := &subscription{make(chan struct{}, 1), make(chan struct{})}
	p := &s.push
	p.Lock()
	d := p.reader(id)
	if d.stream != nil {
		close(d.stream.stop)
	}
	d.stream = sub
	d.expire(time.Now())
	if d.state == "queued" || d.state == "sent" {
		sub.wake <- struct{}{}
	}
	p.Unlock()
	defer func() {
		p.Lock()
		if d.stream == sub {
			d.stream = nil
		}
		p.Unlock()
	}()
	heartbeat := time.NewTicker(interval)
	defer heartbeat.Stop()
	automatic := time.NewTicker(5 * time.Minute)
	defer automatic.Stop()
	for {
		select {
		case <-r.Context().Done():
			return
		case <-sub.stop:
			return
		case <-heartbeat.C:
			if !write(": ping\n\n") {
				return
			}
			continue
		case <-automatic.C:
			p.Lock()
			d.expire(time.Now())
			if d.stream == sub && d.state != "queued" && d.state != "sent" {
				d.request()
			}
			p.Unlock()
			continue
		case <-sub.wake:
		}
		p.Lock()
		d.expire(time.Now())
		delivery := d.delivery
		active := d.stream == sub && (d.state == "queued" || d.state == "sent")
		p.Unlock()
		if !active {
			continue
		}
		data, err := s.pushSnapshot(r)
		p.Lock()
		if d.stream != sub || d.delivery != delivery || (d.state != "queued" && d.state != "sent") {
			p.Unlock()
			continue
		}
		if err != nil {
			d.state = "failed"
			p.Unlock()
			return
		}
		d.state = "sent"
		p.Unlock()
		if !write("id: " + delivery + "\ndata: " + string(data) + "\n\n") {
			return
		}
	}
}
