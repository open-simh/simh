"""Check WTINT, event delivery and busy-loop behavior without a guest disk."""
import re
import subprocess
import tempfile
from pathlib import Path


WTINT = """dep -l 1000 3e
dep -l 1004 c3fffffe
dep PC 1000"""

# Enter VMS PAL via SWPPAL and map one instruction page.
VMS_SETUP = """dep mikasa PALDAPB 1
dep -l 800 a
dep R17 1200
dep R18 4000
dep PC 800
step 1
dep tlb IMINI[0] 0
dep tlb IMINI[2] 0
dep tlb IMINI[3] ffff
dep cpu DMAPEN 0
"""

# V6.2 returns from the idle hook before branching back.
SCHEDULER62 = VMS_SETUP + """dep -l 1000 c3e0007f
dep -l 1100 6bfa8001
dep -l 1200 a2ee1750
dep -l 1204 47ff0419
dep -l 1208 46e50011
dep -l 120c e6200031
dep -l 1210 a74d0048
dep -l 1214 a76d0050
dep -l 1218 6b5a4000
dep -l 121c c3ffff78
dep -l 1750 1
dep -q 48 1100
dep R5 1
dep PC 1000"""

# V7.3 branches back when the idle mask at 1700 contains this CPU. Both
# paths loop here so the untaken BNE can also be exercised under load.
SCHEDULER73 = VMS_SETUP + """dep -l 1000 47ff0400
dep -l 1004 47ff0419
dep -l 1008 c3e0006b
dep -l 11b8 40190059
dep -l 11bc a3190000
dep -l 11c0 f7000203
dep -l 11c4 a22e2900
dep -l 11c8 f2200205
dep -l 11cc a2ee1700
dep -l 11d0 46e50011
dep -l 11d4 f63fff8a
dep -l 11d8 c3ffff89
dep -l 1700 1
dep R5 1
dep R14 0
dep PC 1000"""

# V7.3 loops ending in F63FFF89 can test the first flag with BNE or BEQ.
# Set the flag so each test reaches the final idle-mask check.
SCHEDULER73_89_BNE = VMS_SETUP + """dep -l 1000 c3e00071
dep -l 11c8 a22e2900
dep -l 11cc f620021d
dep -l 11d0 a2ee1700
dep -l 11d4 46e50011
dep -l 11d8 f63fff89
dep -l 11dc c3ffff88
dep -l 1700 1
dep R5 1
dep R14 0
dep PC 1000"""

SCHEDULER73_89_BEQ = (SCHEDULER73_89_BNE.replace("f620021d", "e620021d")
                      + "\ndep -l 2900 1")

# SWPIPL raises IPL to 8, then MTPR_SIRR requests software interrupt 3.
MASKED_INTERRUPT = """dep -l 900 35
dep -l 904 18
dep R16 8
dep PC 900
step 1
dep R16 3
step 1
if mikasa PALIPL!=8 exit 1
dep PC 1000"""

# After the idle interval, verify the request is still pending. Lower IPL
# and require delivery through software interrupt vector 0x530.
CHECK_DELIVERY = """set norunlimit
dep -l 908 19
dep PC 908
step 1
if R0!=8 exit 1
dep mikasa PALSCBB 0
dep -q 530 1400
dep -q 538 0
dep R30 1e00
dep -l 90c 35
dep -l 910 c3ffffff
dep -l 1400 c3ffffff
dep R16 0
dep PC 90c
break 1400
set runlimit 200 instructions
go
if PC!=1400 exit 1
if mikasa PALIPL!=3 exit 1"""


def run(setting, program, after_idle=""):
    sim = Path(__file__).resolve().parents[2] / "BIN/alpha"
    # Permit immediate idling on the 100 Hz board clock. The run limit also
    # checks that idle never skips the stop event.
    commands = f"""set cpu alphaserver1000-4/266
set cpu {setting}
dep int-clock idle_stable 0
dep mikasa PALOS 1
{program}
set runlimit 1000000 instructions
go
show clocks
{after_idle}
exit 0
"""
    with tempfile.TemporaryDirectory() as work:
        script = Path(work) / "idle.ini"
        script.write_text(commands)
        result = subprocess.run([sim, script], capture_output=True, text=True,
                                timeout=30, check=True)
    report = result.stdout
    assert "Run time limit exhausted" in report, report
    ticks = re.search(r"^  Ticks:\s+(\d+)", report, re.MULTILINE)
    assert ticks and int(ticks[1]) > 1, report
    return "Total Time Idled:" in report


if __name__ == "__main__":
    assert run("idle", WTINT)
    assert not run("noidle", WTINT)
    for scheduler in (SCHEDULER62, SCHEDULER73, SCHEDULER73_89_BNE, SCHEDULER73_89_BEQ):
        assert run("idle", scheduler)
        assert not run("noidle", scheduler)
        assert run("idle", scheduler + "\n" + MASKED_INTERRUPT, CHECK_DELIVERY)
    for scheduler in (SCHEDULER73, SCHEDULER73_89_BNE, SCHEDULER73_89_BEQ):
        assert not run("idle", scheduler.replace("dep -l 1700 1", "dep -l 1700 0"))
        # Move the idle mask and its load together. The loop still runs,
        # but the instruction sequence must no longer match.
        assert not run("idle", scheduler.replace("1700", "1704"))
    # Moving the earlier flag's branch target leaves the idle poll intact.
    assert run("idle", SCHEDULER73_89_BEQ.replace("e620021d", "e620021c"))
    # Jump straight to the BNE with a stale, nonzero R17. The instructions
    # in memory still match, but R23 does not contain this CPU's idle bit.
    direct_bne = SCHEDULER73_89_BNE.replace("c3e00071", "c3e00075")
    assert not run("idle", direct_bne + "\ndep R17 1\ndep R23 0")
    # Changing the destination of a discarded register move preserves the
    # loop behavior but invalidates its scheduler signature.
    assert not run("idle", SCHEDULER62.replace("47ff0419", "47ff0418"))
    print("PASS Mikasa WTINT, scheduler idle signature, timer and busy loop")
