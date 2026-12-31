package site

import (
	"bytes"
	"crypto/ed25519"
	"encoding/json"
	"fmt"
	"net/http"
	"strconv"
	"sync"
	"time"

	"github.com/scholay-xsime/xsime/server/internal/identity"
)

const (
	heartbeat    = 25 * time.Second
	streamEvents = 200
	maxRemoved   = 200
)

type deviceRow struct {
	id, platform, name     string
	record                 []byte
	seq, signin            int64
	registered, lastSeenAt int64
}

func (d *deviceRow) described(current bool) map[string]any {
	return map[string]any{"deviceId": d.id, "signedRecord": b64.EncodeToString(d.record), "platform": d.platform, "name": d.name,
		"registeredAt": stamp(d.registered), "lastSeenAt": stamp(d.lastSeenAt), "current": current}
}

func (s *Site) device(owner int64, id string) *deviceRow {
	d := &deviceRow{id: id}
	if !s.one("SELECT signin, record, seq, platform, name, registered, seen FROM devices WHERE account = ? AND id = ?", args(owner, id),
		&d.signin, &d.record, &d.seq, &d.platform, &d.name, &d.registered, &d.lastSeenAt) {
		return nil
	}
	return d
}

// registerDevice takes the record of the device a sign-in runs on: one sign-in, one device.
func (s *Site) registerDevice(c *call) (any, *refusal) {
	in := c.signin
	if !s.allow("device "+strconv.FormatInt(in.id, 10), 60, time.Hour) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many requests. Try again later.")
	}
	signed, ok := decode(c.text("signedRecord"))
	var record *identity.Record
	if ok {
		var err error
		record, err = identity.ParseSigned(signed)
		ok = err == nil
	}
	if !ok {
		return nil, refuse(http.StatusBadRequest, "account_device_invalid", "The device record is not well formed.")
	}
	id, owner, now := record.DeviceID(), in.account.id, s.nowMs()
	if s.one("SELECT 1 FROM removed WHERE account = ? AND id = ?", args(owner, id), new(int)) {
		return nil, refuse(http.StatusConflict, "account_device_removed", "This device was removed from the account.")
	}
	if in.device != "" && in.device != id {
		return nil, refuse(http.StatusConflict, "account_device_bound", "This sign-in has another device.")
	}
	seq := int64(record.Seq)
	stored := s.device(owner, id)
	stale := func() (any, *refusal) {
		return nil, refuse(http.StatusConflict, "account_device_stale", "The device record is not newer than the stored one.").with("seq", strconv.FormatInt(stored.seq, 10))
	}
	encoding := func(signed []byte) []byte { return signed[:len(signed)-ed25519.SignatureSize] }
	switch {
	case stored == nil:
		s.exec("INSERT INTO devices (account, id, signin, record, seq, platform, name, registered, seen) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
			owner, id, in.id, signed, seq, record.Platform, record.Name, now, now)
	case stored.signin == in.id && seq == stored.seq:
		// A call repeated. A signature made anew makes no difference; anything else does.
		if !bytes.Equal(encoding(signed), encoding(stored.record)) {
			return stale()
		}
		return map[string]any{"device": stored.described(true)}, nil
	case seq <= stored.seq:
		return stale()
	default:
		// A record signed after the stored one. Where another sign-in held the device,
		// it lost its tokens without signing out: that one ends, and what waits stays.
		if stored.signin != in.id {
			s.endSignIn(stored.signin, "signed_out", true)
		}
		s.exec("UPDATE devices SET signin = ?, record = ?, seq = ?, platform = ?, name = ?, seen = ? WHERE account = ? AND id = ?",
			in.id, signed, seq, record.Platform, record.Name, now, owner, id)
	}
	s.hub.toAccount(owner, event{"devices", map[string]any{}})
	return map[string]any{"device": s.device(owner, id).described(true)}, nil
}

func (s *Site) devices(c *call) (any, *refusal) {
	list := []map[string]any{}
	var others []map[string]any
	s.each("SELECT id, record, platform, name, registered, seen FROM devices WHERE account = ? ORDER BY seen DESC, id", args(c.signin.account.id), func(scan func(...any)) {
		d := &deviceRow{}
		scan(&d.id, &d.record, &d.platform, &d.name, &d.registered, &d.lastSeenAt)
		if d.id == c.signin.device {
			list = append(list, d.described(true))
		} else {
			others = append(others, d.described(false))
		}
	})
	return map[string]any{"account": c.signin.account.tag, "devices": append(list, others...)}, nil
}

// removeDevice removes a device of the account, the caller's own or another, and
// keeps its key from registering here again.
func (s *Site) removeDevice(c *call) (any, *refusal) {
	owner := c.signin.account.id
	if !s.allow("remove "+strconv.FormatInt(owner, 10), 30, time.Hour) {
		return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many requests. Try again later.")
	}
	id := c.text("deviceId")
	if len(id) != 26 {
		return nil, refuse(http.StatusBadRequest, "account_invalid_request", "No such device.")
	}
	s.exec("INSERT OR REPLACE INTO removed (account, id, at) VALUES (?, ?, ?)", owner, id, s.nowMs())
	s.exec("DELETE FROM removed WHERE account = ? AND id NOT IN (SELECT id FROM removed WHERE account = ? ORDER BY at DESC LIMIT ?)", owner, owner, maxRemoved)
	stored := s.device(owner, id)
	if stored != nil {
		s.endSignIn(stored.signin, "device_removed", false)
	}
	return map[string]any{"removed": stored != nil}, nil
}

// Notifications

type event struct {
	name string
	data any
}

// stream is one sign-in listening. Events wait in ch for the request that writes them.
type stream struct {
	signin, account int64
	ch              chan event
	gone            chan struct{}
	once            sync.Once
}

func (st *stream) drop() { st.once.Do(func() { close(st.gone) }) }

// hub knows who listens. It has a lock of its own: it is told of changes by
// routes that hold the site's.
type hub struct {
	mu      sync.Mutex
	streams map[int64]*stream
}

func newHub() *hub { return &hub{streams: map[int64]*stream{}} }

func (st *stream) put(e event) {
	select {
	case st.ch <- e:
	default:
		// Nobody reads: the connection is closed rather than kept with a gap in it.
		st.drop()
	}
}

// open starts a stream for a sign-in. One it had already is told that it was replaced.
func (h *hub) open(signin, account int64) *stream {
	h.mu.Lock()
	defer h.mu.Unlock()
	if old := h.streams[signin]; old != nil {
		old.put(event{"end", map[string]any{"reason": "replaced"}})
	}
	st := &stream{signin: signin, account: account, ch: make(chan event, streamEvents), gone: make(chan struct{})}
	h.streams[signin] = st
	return st
}

func (h *hub) close(st *stream) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.streams[st.signin] == st {
		delete(h.streams, st.signin)
	}
}

func (h *hub) to(signin int64, e event) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if st := h.streams[signin]; st != nil {
		st.put(e)
	}
}

func (h *hub) toAccount(account int64, e event) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, st := range h.streams {
		if st.account == account {
			st.put(e)
		}
	}
}

func (h *hub) end(signin int64, reason string) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if st := h.streams[signin]; st != nil {
		st.put(event{"end", map[string]any{"reason": reason}})
		delete(h.streams, signin)
	}
}

// standing is where things stand for a sign-in: what `ready` says.
func (s *Site) standing(in *signin) map[string]any {
	var relay any
	if in.device != "" {
		waiting := s.one("SELECT 1 FROM envelopes WHERE account = ? AND recipient = ? AND expires > ? LIMIT 1", args(in.account.id, in.device, s.nowMs()), new(int))
		relay = map[string]any{"waiting": waiting}
	}
	return map[string]any{"relay": relay, "storage": map[string]any{"epoch": in.account.epoch, "cursor": strconv.FormatInt(in.account.change, 10)},
		"heartbeat": int(heartbeat / time.Second)}
}

// events is the stream an app holds open to learn that something waits for it.
// It carries no content, and belongs to the sign-in: it stays open across token
// refreshes and ends when the sign-in does.
func (s *Site) events(w http.ResponseWriter, r *http.Request) {
	var in *signin
	var st *stream
	ready, no := s.locked(func() (any, *refusal) {
		var no *refusal
		if in, no = s.authenticate(r); no != nil {
			return nil, no
		}
		if !s.allow("events "+strconv.FormatInt(in.id, 10), 20, time.Minute) {
			return nil, refuse(http.StatusTooManyRequests, "account_rate_limited", "Too many requests. Try again later.")
		}
		// Opened with the lock held, so no change falls between `ready` and the stream.
		st = s.hub.open(in.id, in.account.id)
		return s.standing(in), nil
	})
	if no != nil {
		writeRefusal(w, no)
		return
	}
	defer s.hub.close(st)
	control := http.NewResponseController(w)
	// The server's time limit for reading a request must not end a stream that is only written to.
	control.SetReadDeadline(time.Time{})
	write := func(e event) bool {
		data, _ := json.Marshal(e.data)
		control.SetWriteDeadline(time.Now().Add(heartbeat))
		if _, err := fmt.Fprintf(w, "event: %s\ndata: %s\n\n", e.name, data); err != nil {
			return false
		}
		return control.Flush() == nil
	}
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("X-Accel-Buffering", "no")
	w.WriteHeader(http.StatusOK)
	if !write(event{"ready", ready}) {
		return
	}
	tick := time.NewTicker(heartbeat)
	defer tick.Stop()
	for {
		select {
		case e := <-st.ch:
			if !write(e) || e.name == "end" {
				return
			}
		case <-st.gone:
			return
		case <-r.Context().Done():
			return
		case <-tick.C:
			// A sign-in that ran out of time ends here: nothing else would tell its stream.
			alive, _ := s.locked(func() (any, *refusal) {
				return s.one("SELECT 1 FROM signins WHERE id = ?", args(in.id), new(int)), nil
			})
			if alive != true {
				write(event{"end", map[string]any{"reason": "signed_out"}})
				return
			}
			if !write(event{"ping", map[string]any{}}) {
				return
			}
		}
	}
}

func (s *Site) deviceRoutes(mux *http.ServeMux) {
	mux.HandleFunc("POST /api/account/device", s.client(s.registerDevice))
	mux.HandleFunc("GET /api/account/devices", s.client(s.devices))
	mux.HandleFunc("POST /api/account/devices/remove", s.client(s.removeDevice))
	mux.HandleFunc("GET /api/account/events", s.events)
}
