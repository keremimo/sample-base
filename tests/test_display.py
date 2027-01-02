# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Kerem Kilic (Ellic Studio)
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import unittest
from test_platform import compile_fixture

ROOT = Path(__file__).resolve().parents[1]


class DisplayTests(unittest.TestCase):
    def test_damage_plan_sends_a_moving_line_a_column_at_a_time(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "display_damage"
            compile_fixture(binary, "tests/display_damage.cpp")
            result = subprocess.run([str(binary)], capture_output=True, text=True, check=True)
            self.assertIn("display damage ok", result.stdout)

    def test_turned_pushes_land_where_landscape_shows_them(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "display_turn"
            compile_fixture(binary, "tests/display_turn.cpp")
            result = subprocess.run([str(binary)], capture_output=True, text=True, check=True)
            self.assertIn("display turn ok", result.stdout)

    def test_host_input_latch_and_layout(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "display-host"
            compile_fixture(binary, "tests/display_host.cpp", "src/drivers/display_host.cpp",
                            extra=("-DHOST_GUI", "-I" + str(ROOT / "tests/juce_stub")))
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_host_icons_are_pngs_of_their_size(self):
        arrays = re.findall(r"png(\d+)\[\] = \{([^}]*)\}", (ROOT / "src/runtime/host_icon.cpp").read_text())
        self.assertEqual([size for size, _ in arrays], ["128", "256"])
        for size, body in arrays:
            png = bytes(int(b, 16) for b in re.findall(r"0x([0-9a-f]{2})", body))
            self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
            self.assertEqual(struct.unpack(">II", png[16:24]), (int(size), int(size)))


if __name__ == "__main__":
    unittest.main()
