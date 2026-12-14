#!/usr/bin/env python3
"""Inspect an awake original X4 over USB CDC. Never enter the bootloader or flash."""

import argparse
import os
import re
import time
from pathlib import Path

import serial
from serial.tools import list_ports

FRAME_BYTES = 800 * 480 // 8
STATUS = re.compile(
    rb"HUB_STATUS version=v[0-9.]+ release=\d+ heap=\d+ min_heap=\d+ uptime_ms=\d+ wifi=[01]"
)


def candidates():
    return [
        p.device
        for p in list_ports.comports()
        if p.vid == 0x303A and p.pid == 0x1001 and not p.device.startswith("/dev/tty.")
    ]


def next_line(stream, deadline):
    line = bytearray()
    while time.monotonic() < deadline:
        chunk = stream.read_until(b"\n", 512)
        line.extend(chunk)
        if len(line) > 1024:
            raise ValueError("Unexpected serial data. Check the port and firmware.")
        if line.endswith(b"\n"):
            return bytes(line).strip()
    raise TimeoutError(
        "No response. Wake the reader and check USB data and firmware support."
    )


def status(stream, deadline):
    stream.write(b"CMD:HUB_STATUS\n")
    while True:
        line = next_line(stream, deadline)
        if STATUS.fullmatch(line):
            return line.decode("ascii")


def screenshot(stream, deadline):
    stream.write(b"CMD:SCREENSHOT\n")
    while True:
        line = next_line(stream, deadline)
        if line.startswith(b"SCREENSHOT_START:"):
            if line != b"SCREENSHOT_START:48000":
                raise ValueError("Unexpected display size for X4")
            break
    pixels = bytearray()
    while len(pixels) < FRAME_BYTES and time.monotonic() < deadline:
        pixels.extend(stream.read(FRAME_BYTES - len(pixels)))
    if len(pixels) != FRAME_BYTES or next_line(stream, deadline) != b"SCREENSHOT_END":
        raise ValueError(
            "Incomplete or interleaved screenshot. Retry when the display is idle."
        )
    return bytes(pixels)


def save_frame(pixels, filename):
    from PIL import Image

    image = Image.frombytes("1", (800, 480), pixels).transpose(
        Image.Transpose.ROTATE_270
    )
    with os.fdopen(
        os.open(filename, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb"
    ) as f:
        image.save(f, "PNG")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["list", "status", "monitor", "screen"])
    parser.add_argument(
        "--port", help="Explicit X4 serial device, e.g. /dev/cu.usbmodem101"
    )
    parser.add_argument("--out", type=Path, help="New private PNG file for screen")
    parser.add_argument("--seconds", type=int, default=15)
    args = parser.parse_args()
    if args.action == "list":
        print(
            "\n".join(candidates()) or "No Espressif USB Serial/JTAG device detected."
        )
        return
    if args.action == "screen" and not args.out:
        parser.error("screen requires --out")
    if not args.port:
        parser.error("Select the X4 using --port after checking list")
    if not 1 <= args.seconds <= 300:
        parser.error("--seconds must be 1 to 300")
    stream = serial.Serial(
        port=None, baudrate=115200, timeout=0.25, write_timeout=1, exclusive=True
    )
    stream.port = args.port
    stream.rts = False
    stream.dtr = False
    with stream:
        deadline = time.monotonic() + args.seconds
        if args.action == "status":
            print(status(stream, deadline))
        elif args.action == "screen":
            save_frame(screenshot(stream, deadline), args.out)
            print(args.out)
        else:
            while time.monotonic() < deadline:
                try:
                    line = next_line(stream, deadline)
                except TimeoutError:
                    return
                if re.match(rb"^\[\d+\] \[(INF|ERR)\] \[(HUB|MEM)\] ", line):
                    print(line.decode("utf-8", "replace"), flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, serial.SerialException) as exc:
        raise SystemExit(str(exc))
