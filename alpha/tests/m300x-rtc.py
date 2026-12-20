"""Test sparse Dallas register access and battery-backed clock state across SIMH runs."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    simulator = parser.parse_args().sim.resolve()
    check_clock_selection(simulator)
    for model, base in (("m300x", 0x1B0400000), ("m400", 0x1F0400000)):
        check_clock(simulator, model, base)


def check_clock_selection(simulator):
    # Both boards calibrate timer 0. Exercise a model switch with and without
    # RESET, reading the Dallas clock to start the workstation's timer.
    commands = ["set on", "on error exit 1", "on step ignore",
                "set cpu alphaserver1000-4/266", "reset all", "show clocks"]
    for model, base in (("m300x", 0x1B0400000), ("m400", 0x1F0400000)):
        commands.append(f"set cpu dec3000-{model}")
        if model == "m400":
            commands.append("reset all")
        commands.extend(["dep -l 1000 6C619000", f"dep r1 {base:X}", "dep pc 1000",
                         "step 1", "show clocks", "set cpu alphaserver1000-4/266",
                         "show clocks"])
    env = os.environ.copy()
    env.pop("ALPHA_M300X_FIXED", None)
    with tempfile.TemporaryDirectory() as work:
        Path(work, "test.ini").write_text("\n".join(commands + ["exit 0"]) + "\n")
        output = subprocess.check_output([simulator, "test.ini"], cwd=work, env=env,
                                         stdin=subprocess.DEVNULL, text=True, timeout=15)
    owners = re.findall(r"clock device is (MIKASA0|M300X0)", output)
    assert owners == ["MIKASA0", "M300X0", "MIKASA0", "M300X0", "MIKASA0"], output


def expected_calendar(stamp, mode):
    tm = time.localtime(stamp) if mode == "LOCAL" else time.gmtime(stamp)
    fields = (tm.tm_sec, tm.tm_min, tm.tm_hour, tm.tm_mday, tm.tm_mon)
    if mode == "OSF":
        return (*fields, (tm.tm_year - 1952) % 100)
    if mode == "UTC":
        return (*fields, tm.tm_year % 100)
    return tuple(int(f"{n:02}", 16) for n in (*fields, tm.tm_year % 100))


def check_clock(simulator, model, base):
    start = [
        "set on", "on error exit 1", "on step ignore",
        f"set cpu dec3000-{model}",
        # Physical HW_STQ R2,0(R1) and HW_LDQ R3,0(R1).
        "dep -q 1000 6C6190007C419000",
    ]

    def write(reg, value):
        return [f"dep r1 {base + 8 * reg:X}", f"dep r2 {value:X}",
                "dep pc 1000", "step 1"]

    def read(reg, expected):
        return [f"dep r1 {base + 8 * reg:X}", "dep pc 1004",
                "step 1", f"if CPU R3!={expected * 0x100000001:X} exit 1"]

    def run(root, commands):
        (root / "test.ini").write_text("\n".join(start + commands + ["exit 0"]) + "\n")
        subprocess.run([simulator, "test.ini"], cwd=root, stdin=subprocess.DEVNULL,
                       check=True, timeout=15)

    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        path = root / "clock.nvr"
        # Only a new battery takes its calendar format from the simulator.
        for mode in ("OSF", "UTC", "LOCAL"):
            before = int(time.time())
            run(root, [f"set m300x rtc={mode}", "attach m300x-nvr new.nvr"])
            after = int(time.time())
            new = root / "new.nvr"
            image = new.read_bytes()
            new.unlink()
            assert image[11] == (2 if mode == "LOCAL" else 6)
            calendar = tuple(image[i] for i in (0, 2, 4, 7, 8, 9))

            assert any(calendar == expected_calendar(t, mode) for t in range(before, after + 2)), calendar

        commands = ["attach m300x-nvr clock.nvr"]
        for reg, value in enumerate((0x55, 0xAA, 0x33, 0x0F), 0x1E):
            commands += read(reg, value)
        # Freeze the clock, then set 28 February 2000, 12:00:00 in binary.
        for reg, value in [(11, 0x86), (0, 0), (2, 0), (4, 12), (6, 2),
                           (7, 28), (8, 2), (9, 0), (63, 0xA5)]:
            commands += write(reg, value)
        # OSF/1 changes the hour from 19 to 12 with the previous hour
        # still present in the high longword of the sparse store.
        commands += write(4, 19) + write(4, (19 << 32) | 12) + read(4, 12)
        commands += write(63, 0x100000002) + read(63, 2)
        commands += write(63, 0x200000077) + read(63, 0x77)
        # A dense quadword addresses two adjacent Dallas registers.
        # The same bytes must remain visible through the sparse mapping.
        pair = ((base & ~0x1FFFFFFF) | ((base & 0xFFFFFFF) >> 1)) + 62 * 4
        commands += [f"dep r1 {pair:X}", "dep r2 7700000033", "dep pc 1000",
                     "step 1", "dep pc 1004", "step 1", "if CPU R3!=7700000033 exit 1"]
        commands += read(62, 0x33) + read(63, 0x77)
        run(root, commands + write(0x1E, 0) + write(11, 6))

        image = bytearray(path.read_bytes())
        assert len(image) == 72
        image[64:] = (int(time.time()) - 86400).to_bytes(8, "little")
        path.write_bytes(image)
        commands = ["set m300x rtc=utc", "attach -r m300x-nvr clock.nvr"]
        # A saved battery with an invalid signature must stay invalid.
        commands += read(0x1E, 0)
        for reg, value in [(11, 6), (9, 0), (8, 2), (7, 29), (6, 3), (63, 0x77)]:
            commands += read(reg, value)
        run(root, commands + write(63, 0))
        assert path.read_bytes() == image
        print(f"PASS {model.upper()} sparse RTC, leap day and NVRAM persistence")


if __name__ == "__main__":
    main()
