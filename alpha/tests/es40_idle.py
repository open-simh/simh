"""Exercise the ES40 OpenVMS and UNIX idle polls through the EV6 translation buffers."""
import re
import subprocess
import tempfile
from pathlib import Path


# Map instruction VA 7000 to PA 3000 and data VA 4000 to PA 4000.
# HW_RET enters kernel mode.
EV6_SETUP = """dep cpu palmode 1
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
dep PC ff0
dep R5 1
"""

# The V7.3 BNE loops if the idle bit is set.
POLL = EV6_SETUP + """dep -l 3000 c3e00073
dep -l 31d0 a2ee1700
dep -l 31d4 46e50011
dep -l 31d8 f63fff89
dep -l 31dc c3ffff88
dep -l 5700 1"""

# The second V8.3 loop checks a CPU mask and a local flag. Route all
# three exits back to the poll so the negative cases keep executing.
POLL83 = EV6_SETUP + """dep -l 3000 21bf4100
dep -l 3004 c3e00072
dep -l 3140 c3e00023
dep -l 31d0 a78dff40
dep -l 31d4 a77c5458
dep -l 31d8 47650018
dep -l 31dc 2ffe0000
dep -l 31e0 e70000a7
dep -l 31e4 2ffe0000
dep -l 31e8 2ffe0000
dep -l 31ec 2ffe0000
dep -l 31f0 a74dffe0
dep -l 31f4 a31a0000
dep -l 31f8 e31fffd1
dep -l 31fc c3fffff4
dep -l 3480 c3ffff53
dep -q 4040 0
dep -q 40e0 4700
dep -l 4700 0
dep -q 5458 1"""


# OSF/1 loads the run queue and three flags. All four point at the
# same zero-filled page here. Map kernel text through the ITB.
UNIX = EV6_SETUP.replace("r12 7000", "r12 FFFFFC0000007000") + """dep -l 3000 217f4100
dep -l 3004 219f4100
dep -l 3008 21bf4100
dep -l 300c 213f4100
dep -l 3010 c3e00061
dep -l 3198 a0ee0000
dep -l 319c e4e00001
dep -l 31a0 47ff041f
dep -l 31a4 a50b0000
dep -l 31a8 f5000006
dep -l 31ac a2cd0000
dep -l 31b0 f6c00004
dep -l 31b4 a2e90000
dep -l 31b8 f6e00002
dep -l 31bc a30c0000
dep -l 31c0 e71ffff5
dep -l 31c4 c3fffff4
dep -q 4100 0"""


# Digital UNIX 4.0 starts the poll at the target of the back edge.
# Bypass the unrelated bookkeeping between the poll and the branch.
DU40 = EV6_SETUP.replace("r12 7000", "r12 FFFFFFFF00007000") + """dep -l 3000 213f4100
dep -l 3004 215f4100
dep -l 3008 21bf4100
dep -l 300c c3e0003c
dep -l 3100 a4490000
dep -l 3104 f440003c
dep -l 3108 47ff041f
dep -l 310c a06a0000
dep -l 3110 221f3fff
dep -l 3114 47d00100
dep -l 3118 24bd0000
dep -l 311c f4600036
dep -l 3120 a08d0000
dep -l 3124 c3e00021
dep -l 31ac e43fffd4
dep -l 31b0 c3ffffd3
dep -l 31f8 c3ffffc1
dep -q 4100 0"""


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
        assert run(mode, UNIX), mode
        assert not run(mode, UNIX, setting="noidle"), mode
        assert not run(mode, UNIX.replace("4100 0", "4100 1")), mode
        assert not run(mode, UNIX.replace("a30c0000", "a30c0004")), mode
        assert not run(mode, UNIX.replace("FFFFFC0000007000", "7000")), mode
        assert run(mode, DU40), mode
        assert not run(mode, DU40.replace("4100 0", "4100 1")), mode
        assert not run(mode, DU40.replace("a4490000", "a4490008")), mode
        assert run(mode, POLL83), mode
        assert not run(mode, POLL83.replace("5458 1", "5458 0")), mode
        assert not run(mode, POLL83.replace("4700 0", "4700 1")), mode
        assert not run(mode, POLL83.replace("31e4 2ffe0000", "31e4 47ff041f")), mode
    print("PASS ES40 idle poll, timer and busy loops")
