"""Test sparse Dallas register access and battery-backed clock state across SIMH runs."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    simulator = parser.parse_args().sim.resolve()
    start = [
        "set on", "on error exit 1", "on step ignore",
        "set cpu dec3000-m300x",
        # Physical HW_STQ R2,0(R1) and HW_LDQ R3,0(R1).
        "dep -q 1000 6C6190007C419000",
    ]

    def write(reg, value):
        return [f"dep r1 {0x1B0400000 + 8 * reg:X}", f"dep r2 {value:X}",
                "dep pc 1000", "step 1"]

    def read(reg, expected):
        return [f"dep r1 {0x1B0400000 + 8 * reg:X}", "dep pc 1004",
                "step 1", f"if CPU R3!={expected * 0x100000001:X} exit 1"]

    def run(root, commands):
        (root / "test.ini").write_text("\n".join(start + commands + ["exit 0"]) + "\n")
        subprocess.run([simulator, "test.ini"], cwd=root, stdin=subprocess.DEVNULL,
                       check=True, timeout=15)

    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        path = root / "clock.nvr"
        commands = ["attach m300x-nvr clock.nvr"]
        # Freeze the clock, then set 28 February 2000, 12:00:00 in binary.
        for reg, value in [(11, 0x86), (0, 0), (2, 0), (4, 12), (6, 2),
                           (7, 28), (8, 2), (9, 0), (63, 0xA5)]:
            commands += write(reg, value)
        # A normal sparse byte store drives lane 0. OSF instead uses a byte
        # RMW on its 8-bit register, keeping the old datum in bits 63:32.
        commands += write(63, 0x100000002) + read(63, 2)
        commands += write(63, 0x200000077) + read(63, 0x77)
        run(root, commands + write(11, 6))

        image = bytearray(path.read_bytes())
        assert len(image) == 72
        image[64:] = (int(time.time()) - 86400).to_bytes(8, "little")
        path.write_bytes(image)
        commands = ["attach -r m300x-nvr clock.nvr"]
        for reg, value in [(11, 6), (9, 0), (8, 2), (7, 29), (6, 3), (63, 0x77)]:
            commands += read(reg, value)
        run(root, commands + write(63, 0))
        assert path.read_bytes() == image
        print("PASS M300X sparse RTC, leap day and NVRAM persistence")


if __name__ == "__main__":
    main()
