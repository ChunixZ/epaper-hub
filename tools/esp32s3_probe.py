#!/usr/bin/env python3
"""Zero-dependency ESP32-S3 USB-Serial/JTAG hardware probe & boot log tool (macOS)."""

import argparse
import fcntl
import os
import select
import struct
import sys
import termios
import time

TIOCM_DTR = 0x002
TIOCM_RTS = 0x004
TIOCMGET = 0x4004746A if sys.platform == "darwin" else 0x5415
TIOCMSET = 0x8004746D if sys.platform == "darwin" else 0x5418
ESP32S3_CHIP_MAGIC = 0x00000009
MAX_SLIP_PACKET = 16384


def _write_all(fd: int, data: bytes) -> None:
    view = memoryview(data)
    written = 0
    while written < len(data):
        try:
            n = os.write(fd, view[written:])
            if n <= 0:
                raise OSError("Short write to serial port")
            written += n
        except BlockingIOError:
            select.select([], [fd], [], 0.1)


def open_serial(port: str) -> int:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0
    attrs[1] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[3] = 0
    attrs[4] = termios.B115200
    attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIFLUSH)
    return fd


def set_lines(fd: int, dtr=None, rts=None) -> None:
    status = struct.unpack("I", fcntl.ioctl(fd, TIOCMGET, struct.pack("I", 0)))[0]
    if dtr is not None:
        status = (status | TIOCM_DTR) if dtr else (status & ~TIOCM_DTR)
    if rts is not None:
        status = (status | TIOCM_RTS) if rts else (status & ~TIOCM_RTS)
    fcntl.ioctl(fd, TIOCMSET, struct.pack("I", status))


def hard_reset(fd: int) -> None:
    set_lines(fd, dtr=False, rts=False)
    time.sleep(0.05)
    set_lines(fd, dtr=False, rts=True)
    time.sleep(0.1)
    set_lines(fd, dtr=False, rts=False)


def enter_download_mode(fd: int) -> None:
    set_lines(fd, dtr=False, rts=False)
    time.sleep(0.1)
    set_lines(fd, dtr=True, rts=False)
    time.sleep(0.1)
    set_lines(fd, rts=True)
    set_lines(fd, dtr=False)
    set_lines(fd, rts=True)
    time.sleep(0.1)
    set_lines(fd, dtr=False, rts=False)
    time.sleep(0.25)
    termios.tcflush(fd, termios.TCIFLUSH)


def slip_encode(pkt: bytes) -> bytes:
    out = bytearray([0xC0])
    for b in pkt:
        if b == 0xC0:
            out.extend([0xDB, 0xDC])
        elif b == 0xDB:
            out.extend([0xDB, 0xDD])
        else:
            out.append(b)
    out.append(0xC0)
    return bytes(out)


def send_cmd(fd: int, op: int, data: bytes = b"", chk: int = 0, timeout: float = 1.0):
    pkt = struct.pack("<BBHI", 0x00, op, len(data), chk) + data
    _write_all(fd, slip_encode(pkt))
    buf = bytearray()
    end = time.time() + timeout
    in_pkt = False
    esc = False
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if not r:
            continue
        try:
            chunk = os.read(fd, 4096)
        except BlockingIOError:
            continue
        if not chunk:
            break
        for b in chunk:
            if b == 0xC0:
                if in_pkt and len(buf) >= 8:
                    direction, resp_op, size, val = struct.unpack("<BBHI", buf[:8])
                    if direction == 0x01 and resp_op == op:
                        return val, bytes(buf[8 : 8 + size])
                buf.clear()
                in_pkt = True
                esc = False
            elif in_pkt:
                if len(buf) >= MAX_SLIP_PACKET:
                    buf.clear()
                    in_pkt = False
                    esc = False
                    continue
                if esc:
                    if b == 0xDC:
                        buf.append(0xC0)
                    elif b == 0xDD:
                        buf.append(0xDB)
                    else:
                        buf.clear()
                        in_pkt = False
                    esc = False
                elif b == 0xDB:
                    esc = True
                else:
                    buf.append(b)
    return None, None


def cmd_bootlog(port: str, duration: float) -> None:
    fd = open_serial(port)
    try:
        hard_reset(fd)
        buf = bytearray()
        end = time.time() + duration
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                try:
                    chunk = os.read(fd, 4096)
                    if chunk:
                        buf.extend(chunk)
                except OSError:
                    pass
        sys.stdout.write(buf.decode("utf-8", errors="replace"))
    finally:
        os.close(fd)


def cmd_info(port: str) -> None:
    fd = open_serial(port)
    try:
        enter_download_mode(fd)
        sync_payload = b"\x07\x07\x12\x20" + b"\x55" * 32
        synced = False
        for _ in range(8):
            val, _ = send_cmd(fd, 0x08, sync_payload, timeout=0.3)
            if val is not None:
                synced = True
                break
        if not synced:
            raise RuntimeError("Failed to sync with ESP32-S3 ROM bootloader")

        def read_reg(addr: int) -> int:
            val, _ = send_cmd(fd, 0x0A, struct.pack("<I", addr), timeout=0.5)
            if val is None:
                raise TimeoutError(f"Timed out reading register 0x{addr:08x}")
            return val

        def write_reg(addr: int, val: int, mask: int = 0xFFFFFFFF, delay_us: int = 0):
            return send_cmd(fd, 0x09, struct.pack("<IIII", addr, val, mask, delay_us), timeout=0.5)

        magic = read_reg(0x40001000)
        if magic != ESP32S3_CHIP_MAGIC:
            raise RuntimeError(
                f"Refusing to probe non-ESP32-S3 chip (CHIP_MAGIC=0x{magic:08x}, expected 0x{ESP32S3_CHIP_MAGIC:08x})"
            )
        wr_dis = read_reg(0x6000702C)
        r0 = read_reg(0x60007030)
        r1 = read_reg(0x60007034)
        r2 = read_reg(0x60007038)
        r3 = read_reg(0x6000703C)
        s = [read_reg(0x60007044 + i * 4) for i in range(6)]

        mac = ":".join(
            f"{b:02X}"
            for b in [
                (s[1] >> 8) & 0xFF,
                s[1] & 0xFF,
                (s[0] >> 24) & 0xFF,
                (s[0] >> 16) & 0xFF,
                (s[0] >> 8) & 0xFF,
                s[0] & 0xFF,
            ]
        )

        pkg_ver = (s[3] >> 21) & 0x7
        flash_cap = (s[3] >> 27) & 0x7
        flash_vendor = s[4] & 0x7
        psram_cap = ((s[4] >> 3) & 0x3) | (((s[5] >> 19) & 0x1) << 2)
        psram_vendor = (s[4] >> 7) & 0x3

        print(f"CHIP_MAGIC: 0x{magic:08x}")
        print(f"Base MAC: {mac}")
        print(f"eFuse Security: WR_DIS=0x{wr_dis:08x}, SECURE_BOOT_EN={(r2 >> 20) & 1}, "
              f"SPI_BOOT_CRYPT_CNT={(r1 >> 18) & 0x7}, DIS_USB_JTAG={(r0 >> 16) & 1}, "
              f"DIS_DOWNLOAD_MODE={r3 & 1}")
        print(f"eFuse Package/Mem: PKG={pkg_ver}, FLASH_CAP={flash_cap} (vendor={flash_vendor}), "
              f"PSRAM_CAP={psram_cap} (vendor={psram_vendor})")

        # SPI Flash JEDEC ID & MD5
        send_cmd(fd, 0x0D, struct.pack("<II", 0, 0), timeout=1.0)
        send_cmd(fd, 0x0B, struct.pack("<IIIIII", 0, 0x400000, 0x10000, 0x1000, 0x100, 0xFFFF), timeout=1.0)

        spi_base = 0x60002000
        old_user = read_reg(spi_base + 0x18)
        old_user1 = read_reg(spi_base + 0x1C)
        old_user2 = read_reg(spi_base + 0x20)

        def spi_read(cmd_byte: int, nbytes: int) -> int:
            write_reg(spi_base + 0x18, (1 << 31) | (1 << 28))
            write_reg(spi_base + 0x1C, 0)
            write_reg(spi_base + 0x20, (7 << 28) | cmd_byte)
            write_reg(spi_base + 0x28, nbytes * 8 - 1)
            write_reg(spi_base + 0x58, 0)
            write_reg(spi_base + 0x00, 1 << 18)
            for _ in range(30):
                if (read_reg(spi_base + 0x00) & (1 << 18)) == 0:
                    break
                time.sleep(0.005)
            return read_reg(spi_base + 0x58)

        try:
            jedec = spi_read(0x9F, 3)
            sr1 = spi_read(0x05, 1) & 0xFF
            sr2 = spi_read(0x35, 1) & 0xFF
        finally:
            write_reg(spi_base + 0x18, old_user)
            write_reg(spi_base + 0x1C, old_user1)
            write_reg(spi_base + 0x20, old_user2)

        mfg, mem_type, cap_code = jedec & 0xFF, (jedec >> 8) & 0xFF, (jedec >> 16) & 0xFF
        size_mb = (1 << cap_code) // (1024 * 1024) if 0x14 <= cap_code <= 0x20 else 0
        print(f"SPI Flash JEDEC: 0x{mfg:02X} 0x{mem_type:02X} 0x{cap_code:02X} ({size_mb} MB), "
              f"SR1=0x{sr1:02X}, SR2=0x{sr2:02X} (QE={(sr2 >> 1) & 1})")

        _, md5_data = send_cmd(fd, 0x13, struct.pack("<IIII", 0, 0x400000, 0, 0), timeout=8.0)
        if md5_data and len(md5_data) >= 32:
            print(f"Full 4MB Flash MD5: {md5_data[:32].decode('ascii', errors='replace')}")
    finally:
        hard_reset(fd)
        os.close(fd)


def main() -> None:
    parser = argparse.ArgumentParser(description="ESP32-S3 USB-Serial/JTAG probe utility")
    sub = parser.add_subparsers(dest="command", required=True)

    p_info = sub.add_parser("info", help="Read chip eFuse, SPI Flash JEDEC ID, and 4MB Flash MD5")
    p_info.add_argument("--port", required=True, help="Explicit ESP32-S3 serial port path")

    p_log = sub.add_parser("bootlog", help="Reset board and capture serial boot log")
    p_log.add_argument("--port", required=True, help="Explicit ESP32-S3 serial port path")
    p_log.add_argument("--duration", type=float, default=12.0)

    args = parser.parse_args()
    if args.command == "info":
        cmd_info(args.port)
    elif args.command == "bootlog":
        cmd_bootlog(args.port, args.duration)


if __name__ == "__main__":
    main()
