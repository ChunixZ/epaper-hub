import json
import tempfile
import unittest
from pathlib import Path

import firmware


class Versions(unittest.TestCase):
    def test_interleaved_allocations(self):
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "versions.json"
            file.write_text("[]")
            for model in [firmware.X4, firmware.WAVE, firmware.WAVE, firmware.X4]:
                firmware.reserve(model, file)
            rows = firmware.read(file)
            self.assertEqual([r["version"] for r in rows], ["v0.9.5", "v0.9.6", "v0.9.7", "v0.9.8"])
            self.assertEqual([r.get("release") for r in rows], [4, None, None, 5])
            self.assertEqual(file.stat().st_mode & 0o777, 0o644)
            # Minor/major bumps remain valid and reserve increments the latest version.
            rows.append({"version": "v1.0.0", "model": firmware.WAVE})
            file.write_text(json.dumps(rows))
            firmware.reserve(firmware.X4, file)
            updated = firmware.read(file)
            self.assertEqual(updated[-1], {"version": "v1.0.1", "model": firmware.X4, "release": 6})
            file.with_suffix(".lock").touch()
            with self.assertRaises(SystemExit):
                firmware.reserve(firmware.WAVE, file)
            file.write_text(json.dumps(rows + rows))
            with self.assertRaises(ValueError):
                firmware.read(file)


if __name__ == "__main__":
    unittest.main()
