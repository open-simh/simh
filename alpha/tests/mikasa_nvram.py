"""Check that rejecting a CMOS image preserves the active image and its contents."""
import subprocess
import tempfile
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


def run():
    simulator = Path(__file__).resolve().parents[2] / "BIN/alpha"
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
    print("PASS Mikasa NVRAM image selection")
