package site

import (
	"net/http"
	"regexp"
	"strconv"
	"time"
)

const (
	maxObjectBytes     = 262144
	maxObjects         = 5000
	maxStorageBytes    = 32 << 20
	tombstoneDays      = 90
	writesPerMinute    = 60
	changesAnswerBytes = 2 << 20
)

var collectionShape = regexp.MustCompile(`^[a-z0-9][a-z0-9._-]{0,63}$`)
var objectShape = regexp.MustCompile(`^[A-Za-z0-9._~-]{1,128}$`)
var cursorShape = regexp.MustCompile(`^[0-9]{1,18}$`)

type object struct {
	collection, id   string
	version, updated int64
	deleted          bool
	bytes            []byte
}

// described is the object as `changes` lists it. A deletion mark has no bytes.
func (o *object) described() map[string]any {
	var ciphertext any
	if !o.deleted {
		ciphertext = b64.EncodeToString(o.bytes)
	}
	return map[string]any{"collection": o.collection, "id": o.id, "version": o.version, "deleted": o.deleted, "ciphertext": ciphertext, "updatedAt": stamp(o.updated)}
}

func epochChanged(a *account) *refusal {
	return refuse(http.StatusConflict, "storage_epoch_changed", "The account's storage was emptied since.").with("epoch", a.epoch)
}

func invalidStorage() *refusal {
	return refuse(http.StatusBadRequest, "storage_invalid_request", "The request is not well formed.")
}

// reading counts `status` and `changes` together.
func (s *Site) reading(next route) http.HandlerFunc {
	return s.client(func(c *call) (any, *refusal) {
		if !s.allow("read "+strconv.FormatInt(c.signin.id, 10), callsPerMinute, time.Minute) {
			return nil, refuse(http.StatusTooManyRequests, "storage_rate_limited", "Too many requests. Try again in a minute.")
		}
		return next(c)
	})
}

func (s *Site) storageStatus(c *call) (any, *refusal) {
	a := c.signin.account
	var objects, bytes int64
	s.one("SELECT COUNT(*), COALESCE(SUM(size), 0) FROM objects WHERE account = ? AND deleted = 0", args(a.id), &objects, &bytes)
	return map[string]any{"epoch": a.epoch, "cursor": strconv.FormatInt(a.change, 10), "objects": objects, "bytes": bytes, "writable": a.member, "deleteAt": nil,
		"limits": map[string]any{"objects": maxObjects, "bytes": maxStorageBytes, "objectBytes": maxObjectBytes}}, nil
}

// changes lists what changed after a cursor, oldest change first. An object that
// changed several times since appears once, as it is now.
func (s *Site) changes(c *call) (any, *refusal) {
	a, query := c.signin.account, c.r.URL.Query()
	if text := query.Get("epoch"); text != "" && text != strconv.FormatInt(a.epoch, 10) {
		return nil, epochChanged(a)
	}
	limit, after, collection := 100, int64(0), query.Get("collection")
	if text := query.Get("limit"); text != "" {
		n, err := strconv.Atoi(text)
		if err != nil || n < 1 {
			return nil, invalidStorage()
		}
		limit = min(n, 200)
	}
	if text := query.Get("after"); text != "" {
		if !cursorShape.MatchString(text) {
			return nil, invalidStorage()
		}
		after, _ = strconv.ParseInt(text, 10, 64)
	}
	if collection != "" && !collectionShape.MatchString(collection) {
		return nil, invalidStorage()
	}
	// Whoever stands before a deletion mark that was cleared away may have missed the deletion.
	if after != 0 && after < a.cleared {
		return nil, refuse(http.StatusGone, "storage_cursor_expired", "Read the changes again from the start.").with("epoch", a.epoch)
	}
	list, size, more, cursor := []map[string]any{}, 0, false, a.change
	s.each(`SELECT collection, id, version, change, deleted, updated, bytes FROM objects
		WHERE account = ? AND change > ? AND (? = '' OR collection = ?) ORDER BY change LIMIT ?`,
		args(a.id, after, collection, collection, limit+1), func(scan func(...any)) {
			o := &object{}
			var change int64
			scan(&o.collection, &o.id, &o.version, &change, &o.deleted, &o.updated, &o.bytes)
			if more || len(list) == limit || (len(list) > 0 && size+len(o.bytes) > changesAnswerBytes) {
				more = true
				return
			}
			size += len(o.bytes)
			cursor = change
			list = append(list, o.described())
		})
	if !more {
		cursor = a.change
	}
	return map[string]any{"epoch": a.epoch, "cursor": strconv.FormatInt(cursor, 10), "more": more, "changes": list}, nil
}

// write takes a list of writes and deletions, each on its own: one that is
// refused does not hold back the others.
func (s *Site) write(c *call) (any, *refusal) {
	a := c.signin.account
	if !a.member {
		return nil, refuse(http.StatusForbidden, "storage_membership_required", "This account may not write.")
	}
	if !s.allow("write "+strconv.FormatInt(a.id, 10), writesPerMinute, time.Minute) {
		return nil, refuse(http.StatusTooManyRequests, "storage_rate_limited", "Too many requests. Try again in a minute.")
	}
	writes, ok := c.body["writes"].([]any)
	if !ok || len(writes) < 1 || len(writes) > 100 {
		return nil, invalidStorage()
	}
	if epoch, ok := whole(c.body["epoch"]); !ok || epoch != a.epoch {
		return nil, epochChanged(a)
	}
	results, answered, changed := []map[string]any{}, 0, false
	s.atomically(func() {
		for _, one := range writes {
			entry, _ := one.(map[string]any)
			result := s.writeOne(a, entry, &answered)
			changed = changed || result["error"] == nil
			results = append(results, result)
		}
	})
	if changed {
		s.hub.toAccount(a.id, event{"storage", map[string]any{"epoch": a.epoch, "cursor": strconv.FormatInt(a.change, 10)}})
	}
	return map[string]any{"epoch": a.epoch, "results": results}, nil
}

// writeOne does one entry and returns its result. answered counts the bytes of
// the objects the answer already carries.
func (s *Site) writeOne(a *account, entry map[string]any, answered *int) map[string]any {
	collection, _ := entry["collection"].(string)
	id, _ := entry["id"].(string)
	result := map[string]any{"collection": collection, "id": id}
	base, hasBase := whole(entry["base"])
	deleting := entry["deleted"] == true
	var bytes []byte
	if text, isText := entry["ciphertext"].(string); isText && !deleting {
		bytes, _ = decode(text)
	}
	if !collectionShape.MatchString(collection) || !objectShape.MatchString(id) || !hasBase || (!deleting && len(bytes) == 0) {
		result["error"] = "storage_invalid"
		return result
	}
	if len(bytes) > maxObjectBytes {
		result["error"] = "storage_too_large"
		return result
	}
	now := &object{collection: collection, id: id}
	var size int64
	there := s.one("SELECT version, deleted, size, updated, bytes FROM objects WHERE account = ? AND collection = ? AND id = ?", args(a.id, collection, id),
		&now.version, &now.deleted, &size, &now.updated, &now.bytes)
	// Nothing can be deleted that was never there: it would leave a mark for nothing.
	if deleting && !there && base == 0 {
		result["error"] = "storage_invalid"
		return result
	}
	if base != now.version {
		result["error"] = "storage_conflict"
		// The first always has the object as it is now; the others while the answer stays small.
		if *answered == 0 || *answered+len(now.bytes) <= changesAnswerBytes {
			current := map[string]any{"version": 0, "deleted": false, "ciphertext": nil, "updatedAt": nil}
			if there {
				current = now.described()
				delete(current, "collection")
				delete(current, "id")
			}
			result["current"] = current
			*answered += max(len(now.bytes), 1)
		}
		return result
	}
	if !deleting {
		var objects, total int64
		s.one("SELECT COUNT(*), COALESCE(SUM(size), 0) FROM objects WHERE account = ? AND deleted = 0", args(a.id), &objects, &total)
		if !there || now.deleted {
			objects++
		}
		if objects > maxObjects || total-size+int64(len(bytes)) > maxStorageBytes {
			result["error"] = "storage_full"
			return result
		}
	}
	a.change++
	s.exec("UPDATE accounts SET change = ? WHERE id = ?", a.change, a.id)
	s.exec(`INSERT INTO objects (account, collection, id, version, change, deleted, size, updated, bytes) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
		ON CONFLICT (account, collection, id) DO UPDATE SET version = excluded.version, change = excluded.change, deleted = excluded.deleted,
		size = excluded.size, updated = excluded.updated, bytes = excluded.bytes`,
		a.id, collection, id, base+1, a.change, deleting, len(bytes), s.nowMs(), bytes)
	if deleting {
		s.spareMarks(a)
	}
	result["version"] = base + 1
	return result
}

// maxMarks is maxObjects, except in this package's own tests.
var maxMarks int64 = maxObjects

// spareMarks keeps an account to as many deletion marks as it may have objects.
// Deleting is never refused for room, so the oldest marks go before their 90
// days instead, which costs a device that was away a full fetch and nothing else.
func (s *Site) spareMarks(a *account) {
	var marks int64
	s.one("SELECT COUNT(*) FROM objects WHERE account = ? AND deleted = 1", args(a.id), &marks)
	if marks <= maxMarks {
		return
	}
	var upTo int64
	s.one("SELECT change FROM objects WHERE account = ? AND deleted = 1 ORDER BY change LIMIT 1 OFFSET ?", args(a.id, marks-maxMarks-1), &upTo)
	s.exec("DELETE FROM objects WHERE account = ? AND deleted = 1 AND change <= ?", a.id, upTo)
	s.exec("UPDATE accounts SET cleared = MAX(cleared, ?) WHERE id = ?", upTo, a.id)
	a.cleared = max(a.cleared, upTo)
}

// reset deletes everything the account has stored and moves the epoch on: for a
// user who lost the key, or wants the server emptied.
func (s *Site) reset(c *call) (any, *refusal) {
	a := c.signin.account
	if !s.allow("reset "+strconv.FormatInt(a.id, 10), 5, time.Hour) {
		return nil, refuse(http.StatusTooManyRequests, "storage_rate_limited", "Too many requests. Try again later.")
	}
	if epoch, ok := whole(c.body["epoch"]); !ok || epoch != a.epoch {
		return nil, epochChanged(a)
	}
	s.atomically(func() {
		s.exec("DELETE FROM objects WHERE account = ?", a.id)
		s.exec("UPDATE accounts SET epoch = epoch + 1, change = 0, cleared = 0 WHERE id = ?", a.id)
	})
	a.epoch, a.change = a.epoch+1, 0
	s.hub.toAccount(a.id, event{"storage", map[string]any{"epoch": a.epoch, "cursor": "0"}})
	return map[string]any{"epoch": a.epoch, "cursor": "0"}, nil
}

func (s *Site) storageRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /api/storage/status", s.reading(s.storageStatus))
	mux.HandleFunc("GET /api/storage/changes", s.reading(s.changes))
	mux.HandleFunc("POST /api/storage/write", s.client(s.write))
	mux.HandleFunc("POST /api/storage/reset", s.client(s.reset))
}
