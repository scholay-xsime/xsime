package aigateway

import "time"

// SetClock lets tests control time for the gateway and its rate limiter.
func (g *Gateway) SetClock(now func() time.Time) {
	g.now = now
	g.limiter.Now = now
}
