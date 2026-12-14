package hub

import (
	"context"
	"net"
	"time"

	"golang.org/x/sys/unix"
)

type streamConnKey struct{}

// A write deadline cannot detect a sleeping reader while heartbeats still fit
// in the server's TCP send buffer. Limit unacknowledged data to three intervals.
func StreamConnContext(ctx context.Context, conn net.Conn) context.Context {
	if tcp, ok := conn.(*net.TCPConn); ok {
		return context.WithValue(ctx, streamConnKey{}, tcp)
	}
	return ctx
}

func streamTimeout(ctx context.Context, timeout time.Duration) {
	conn, _ := ctx.Value(streamConnKey{}).(*net.TCPConn)
	if conn == nil {
		return
	}
	raw, err := conn.SyscallConn()
	if err != nil {
		return
	}
	// Best effort. Fall back to normal TCP retransmits on unsupported kernels.
	_ = raw.Control(func(fd uintptr) {
		_ = unix.SetsockoptInt(int(fd), unix.IPPROTO_TCP, unix.TCP_USER_TIMEOUT, int(timeout.Milliseconds()))
	})
}
