"""Exercise the ES40 OpenVMS idle poll through the EV6 translation buffers."""
import re
import subprocess
import tempfile
from pathlib import Path


# Map instruction VA 7000 to PA 3000 and data VA 5700 to PA 5700.
# HW_RET enters kernel mode. The V7.3 BNE loops if the idle bit is set.
POLL = """dep cpu palmode 1
dep r12 7000
dep r13 2100
dep r14 4000
dep r15 200001100
dep r16 600000
dep -l 0FF0 77FF1100
dep -l 0FF4 77FF0300
dep -l 0FF8 77FFA300
dep -l 0FFC 77F01000
dep -l 1000 77EC0000
dep -l 1004 77ED0100
dep -l 1008 77EE2000
dep -l 100C 77EEA000
dep -l 1010 77EF2100
dep -l 1014 77EFA100
dep -l 1018 7BECA000
dep -l 3000 c3e00073
dep -l 31d0 a2ee1700
dep -l 31d4 46e50011
dep -l 31d8 f63fff89
dep -l 31dc c3ffff88
dep -l 5700 1
dep R5 1
dep PC ff0"""


def run(mode, program=POLL, setting="idle"):
    sim = Path(__file__).resolve().parents[2] / "BIN/alpha"
    commands = f"""set on
on error exit 1
set cpu es40
set cpu 256m
reset es40
set cpu nojit
{mode}
set cpu {setting}
dep int-clock idle_stable 0
{program}
set runlimit 100000 instructions
set noon
go
show clocks
quit
"""
    with tempfile.TemporaryDirectory() as work:
        script = Path(work) / "idle.ini"
        script.write_text(commands)
        report = subprocess.run([sim, script], capture_output=True, text=True,
                                timeout=30, check=True).stdout
    assert "Run time limit exhausted" in report, report
    ticks = re.search(r"^  Ticks:\s+(\d+)", report, re.MULTILINE)
    assert ticks and int(ticks[1]) > 1, report
    return "Total Time Idled:" in report


if __name__ == "__main__":
    for mode in ("set cpu cache=disable", "set cpu cache=enable",
                 "set cpu cache=enable\nset cpu jit"):
        assert run(mode), mode
        assert not run(mode, setting="noidle"), mode
        assert not run(mode, POLL.replace("5700 1", "5700 0")), mode
        # A different load offset preserves the branch outcome but invalidates
        # the scheduler signature. This busy loop must never trigger idle.
        moved = POLL.replace("a2ee1700", "a2ee1704").replace("5700 1", "5704 1")
        assert not run(mode, moved), mode
    print("PASS ES40 idle poll, timer and busy loops")
