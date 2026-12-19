"""Check Mikasa RTC year encoding and preservation of the active CMOS image."""
import re
import subprocess
import tempfile
import time
from pathlib import Path


def write_cmos(index, value):
    # SRM CSERVE sparse I/O writes. RTC data port 0x71 uses byte lane 1.
    return f"""dep R17 1C0000E00
dep R18 {index:X}
dep PC 1000
step 1
dep R17 1C0000E20
dep R18 {value << 8:X}
dep PC 1000
step 1"""


def read_year():
    return """dep R16 11
dep R17 1C0000E00
dep R18 9
dep PC 1000
step 1
dep R16 10
dep R17 1C0000E20
dep PC 1000
step 1
ex R0"""


def check_clock(simulator):
    commands = f"""set cpu alphaserver1000-4/266
dep -l 1000 9
dep R1 4
{read_year()}
set mikasa rtc=osf
{read_year()}
dep R16 11
{write_cmos(0x0B, 6)}
{read_year()}
set mikasa rtc=local
{read_year()}
quit
"""
    before = time.time()
    result = subprocess.run([simulator], input=commands, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            check=True, timeout=15)
    after = time.time()
    years = [int(x, 16) >> 8 for x in re.findall(r"R0:\s*([0-9A-Fa-f]+)", result.stdout)]
    local = {time.localtime(t).tm_year % 100 for t in (before, after)}
    osf = {(time.gmtime(t).tm_year - 1952) % 100 for t in (before, after)}
    assert len(years) == 4, result.stdout
    assert years[0] in {int(str(y), 16) for y in local}, result.stdout
    assert years[1] in {int(str(y), 16) for y in osf}, result.stdout
    assert years[2] in osf and years[3] in local, result.stdout


def run():
    simulator = Path(__file__).resolve().parents[2] / "BIN/alpha"
    check_clock(simulator)
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for size in (3, 129):
            rejected = root / f"bad-{size}"
            rejected.write_bytes(b"X" * size)
            active = root / f"good-{size}"
            commands = f"""set cpu alphaserver1000-4/266
dep -l 1000 9
dep R1 4
dep R16 11
set mikasa nvram={active}
{write_cmos(0x40, 0x42)}
set mikasa nvram={rejected}
{write_cmos(0x41, 0x43)}
quit
"""
            result = subprocess.run([simulator], input=commands, text=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    check=True, timeout=15)
            assert "is not 128 bytes" in result.stdout, result.stdout
            assert rejected.read_bytes() == b"X" * size
            image = active.read_bytes()
            assert len(image) == 128 and image[0x40:0x42] == b"BC"


if __name__ == "__main__":
    run()
    print("PASS Mikasa RTC year and NVRAM image selection")
