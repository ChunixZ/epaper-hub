import io
import tempfile
import time
import unittest
from pathlib import Path

from PIL import Image
import x4_usb


class SerialFixture(io.BytesIO):
    def read_until(self, terminator, limit):
        return self.readline(limit)

    def write(self, cmd):
        self.command = cmd
        return len(cmd)


class UsbTests(unittest.TestCase):
    def test_status(self):
        message = b"HUB_STATUS version=v0.9.7 release=5 heap=60000 min_heap=20000 uptime_ms=999 wifi=0"
        stream = SerialFixture(b"[debug]\n" + message + b"\r\n")
        self.assertEqual(x4_usb.status(stream, time.monotonic() + 1), message.decode())
        self.assertEqual(stream.command, b"CMD:HUB_STATUS\n")

    def test_pixels(self):
        data = b"\x00\n\xff" * 16000
        stream = SerialFixture(
            b"SCREENSHOT_START:48000\r\n" + data + b"SCREENSHOT_END\n"
        )
        frame = x4_usb.screenshot(stream, time.monotonic() + 1)
        self.assertEqual(stream.command, b"CMD:SCREENSHOT\n")
        self.assertEqual(frame, data)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "frame.png"
            x4_usb.save_frame(frame, out)
            with Image.open(out) as image:
                self.assertEqual(image.size, (480, 800))
            with self.assertRaises(FileExistsError):
                x4_usb.save_frame(frame, out)

    def test_reject_wrong_size_and_corrupt_trailer(self):
        for data in (
            b"SCREENSHOT_START:12\n",
            b"SCREENSHOT_START:48000\n" + b"x" * 48000 + b"bad\n",
        ):
            with self.assertRaises(ValueError):
                x4_usb.screenshot(SerialFixture(data), time.monotonic() + 1)


if __name__ == "__main__":
    unittest.main()
