//go:build !linux

package hub

import (
	"context"
	"net"
	"time"
)

func StreamConnContext(ctx context.Context, _ net.Conn) context.Context { return ctx }
func streamTimeout(context.Context, time.Duration)                      {}
