package site

import (
	"net/http"
	"regexp"
	"strconv"
	"time"
)

// What the official service allows by default. The apps are built around these numbers.
const (
	maxEnvelopeBytes = 98304
	inboxEnvelopes   = 200
	inboxBytes       = 8 << 20
	keepDays         = 7
	sendsPerMinute   = 60
	callsPerMinute   = 120
	inboxAnswerBytes = 1 << 20
)

var numberShape = regexp.MustCompile(`^[A-Za-z0-9_-]{16,64}$`)
var receiptShape = regexp.MustCompile(`^[0-9]{1,18}$`)

// relay is a route of the device relay: for a sign-in that has registered its
// device, and not too often.
func (s *Site) relay(name string, next route) http.HandlerFunc {
	return s.client(func(c *call) (any, *refusal) {
		if c.signin.device == "" {
			return nil, refuse(http.StatusConflict, "relay_device_required", "Register this device first.")
		}
		if !s.allow(name+" "+strconv.FormatInt(c.signin.id, 10), callsPerMinute, time.Minute) {
			return nil, refuse(http.StatusTooManyRequests, "relay_rate_limited", "Too many requests. Try again in a minute.")
		}
		return next(c)
	})
}

// send stores an envelope for another device of the same account. The server
// cannot read it and keeps it until that device has fetched it.
func (s *Site) send(c *call) (any, *refusal) {
	in, now := c.signin, s.nowMs()
	owner := in.account.id
	if !in.account.member {
		return nil, refuse(http.StatusForbidden, "relay_membership_required", "This account may not send.")
	}
	invalid := refuse(http.StatusBadRequest, "relay_invalid_request", "The envelope is not well formed.")
	to, id := c.text("to"), c.text("id")
	if !numberShape.MatchString(id) || to == "" {
		return nil, invalid
	}
	expires := now + keepDays*day
	if given, there := c.body["expiresAt"]; there && given != nil {
		text, _ := given.(string)
		at, err := time.Parse(time.RFC3339Nano, text)
		if err != nil || at.UnixMilli() <= now {
			return nil, invalid
		}
		expires = min(expires, at.UnixMilli())
	}
	bytes, ok := decode(c.text("ciphertext"))
	if !ok || len(bytes) == 0 {
		return nil, invalid
	}
	if len(bytes) > maxEnvelopeBytes {
		return nil, refuse(http.StatusRequestEntityTooLarge, "relay_too_large", "The envelope is too large.")
	}
	recipient := s.device(owner, to)
	if recipient == nil {
		return nil, refuse(http.StatusNotFound, "relay_recipient_unknown", "No such device on this account.")
	}
	// A number that still waits is the same message sent again.
	var kept int64
	if s.one("SELECT expires FROM envelopes WHERE account = ? AND sender = ? AND id = ? AND expires > ?", args(owner, in.device, id, now), &kept) {
		return map[string]any{"id": id, "stored": false, "expiresAt": stamp(kept)}, nil
	}
	var count, size int64
	s.one("SELECT COUNT(*), COALESCE(SUM(size), 0) FROM envelopes WHERE account = ? AND recipient = ? AND expires > ?", args(owner, to, now), &count, &size)
	if count >= inboxEnvelopes || size+int64(len(bytes)) > inboxBytes {
		return nil, refuse(http.StatusConflict, "relay_inbox_full", "The receiving device has too much waiting.")
	}
	if !s.allow("sent "+strconv.FormatInt(owner, 10), sendsPerMinute, time.Minute) {
		return nil, refuse(http.StatusTooManyRequests, "relay_rate_limited", "Too many envelopes. Try again in a minute.")
	}
	s.exec("DELETE FROM envelopes WHERE account = ? AND sender = ? AND id = ?", owner, in.device, id)
	s.exec("INSERT INTO envelopes (account, recipient, sender, id, size, sent, expires, bytes) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
		owner, to, in.device, id, len(bytes), now, expires, bytes)
	s.hub.to(recipient.signin, event{"relay", map[string]any{"waiting": true}})
	return map[string]any{"id": id, "stored": true, "expiresAt": stamp(expires)}, nil
}

// inbox lists what waits for the calling device, oldest first. An envelope stays
// until it is acknowledged.
func (s *Site) inbox(c *call) (any, *refusal) {
	invalid := refuse(http.StatusBadRequest, "relay_invalid_request", "The request is not well formed.")
	query := c.r.URL.Query()
	limit, after := 20, int64(0)
	if text := query.Get("limit"); text != "" {
		n, err := strconv.Atoi(text)
		if err != nil || n < 1 {
			return nil, invalid
		}
		limit = min(n, 50)
	}
	if text := query.Get("after"); text != "" {
		if !receiptShape.MatchString(text) {
			return nil, invalid
		}
		after, _ = strconv.ParseInt(text, 10, 64)
	}
	envelopes, size, more := []map[string]any{}, 0, false
	s.each(`SELECT receipt, id, sender, sent, expires, bytes FROM envelopes
		WHERE account = ? AND recipient = ? AND receipt > ? AND expires > ? ORDER BY receipt LIMIT ?`,
		args(c.signin.account.id, c.signin.device, after, s.nowMs(), limit+1), func(scan func(...any)) {
			var receipt, sent, expires int64
			var id, sender string
			var bytes []byte
			scan(&receipt, &id, &sender, &sent, &expires, &bytes)
			if more || len(envelopes) == limit || (len(envelopes) > 0 && size+len(bytes) > inboxAnswerBytes) {
				more = true
				return
			}
			size += len(bytes)
			envelopes = append(envelopes, map[string]any{"receipt": strconv.FormatInt(receipt, 10), "id": id, "from": sender,
				"sentAt": stamp(sent), "expiresAt": stamp(expires), "ciphertext": b64.EncodeToString(bytes)})
		})
	return map[string]any{"envelopes": envelopes, "more": more}, nil
}

// ack deletes envelopes of the calling device. A receipt that is not its own, or is gone, is passed over.
func (s *Site) ack(c *call) (any, *refusal) {
	receipts, ok := c.body["receipts"].([]any)
	if !ok || len(receipts) > 200 {
		return nil, refuse(http.StatusBadRequest, "relay_invalid_request", "The request is not well formed.")
	}
	var deleted int64
	for _, one := range receipts {
		text, _ := one.(string)
		if !receiptShape.MatchString(text) {
			continue
		}
		receipt, _ := strconv.ParseInt(text, 10, 64)
		deleted += s.exec("DELETE FROM envelopes WHERE receipt = ? AND account = ? AND recipient = ?", receipt, c.signin.account.id, c.signin.device)
	}
	return map[string]any{"deleted": deleted}, nil
}

func (s *Site) relayRoutes(mux *http.ServeMux) {
	mux.HandleFunc("POST /api/relay/send", s.relay("send", s.send))
	mux.HandleFunc("GET /api/relay/inbox", s.relay("inbox", s.inbox))
	mux.HandleFunc("POST /api/relay/ack", s.relay("ack", s.ack))
}
