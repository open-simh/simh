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

# Early AXP releases use distinct registers for their idle masks.
SCHEDULER10 = VMS_SETUP + """dep -l 1000 c3e00068
dep -l 11a4 c3e0000f
dep -l 11e4 48207798
dep -l 11e8 232e13d0
dep -l 11ec 43380017
dep -l 11f0 4420f016
dep -l 11f4 2f170000
dep -l 11f8 4b1700d8
dep -l 11fc 4b16069c
dep -l 1200 f39fffe8
dep -l 1204 c3ffffe7
dep -l 13d0 1
dep PC 1000"""

SCHEDULER151 = VMS_SETUP + """dep -l 1000 c3e0006f
dep -l 11c0 c3e0000b
dep -l 11f0 42fc0530
dep -l 11f4 ea000054
dep -l 11f8 a36e16a8
dep -l 11fc 47610010
dep -l 1200 f61fffef
dep -l 1204 c3ffffee
dep -l 16a8 1
dep R1 1
dep PC 1000"""

# V6.1 tests the idle bit directly. V7.0 calls the hook with a layout
# otherwise close to V6.2.
SCHEDULER61 = VMS_SETUP + """dep -l FF8 c3e00081
dep -l 1000 c3e0007f
dep -l 1200 a38e2258
dep -l 1204 f7800048
dep -l 1208 a36e1750
dep -l 120c 47650011
dep -l 1210 f63fff79
dep -l 1214 c3ffff7a
dep -l 1750 1
dep R5 1
dep PC 1000"""

SCHEDULER70 = (SCHEDULER62.replace("1750", "1740")
               .replace("a74d0048", "a74d0080").replace("a76d0050", "a76d0088")
               .replace("dep -q 48", "dep -q 80").replace("c3ffff78", "c3ffff76")
               + "\ndep -l FF8 c3e00081")

# V7.1 and V7.1-2 return through the instruction immediately before BR.
SCHEDULER71 = VMS_SETUP + """dep -l 1000 c3e0002b
dep -l 10b0 c3e0008b
dep -l 12e0 a2ee1740
dep -l 12e4 233f0000
dep -l 12e8 46e50011
dep -l 12ec e620009a
dep -l 12f0 a74d0080
dep -l 12f4 a76d0088
dep -l 12f8 6b5a4000
dep -l 12fc 47fe041e
dep -l 1300 c3ffff6b
dep -l 1740 1
dep -l 1800 6bfa8001
dep -q 2080 1800
dep R5 1
dep R13 2000
dep PC 1000"""

# V7.2 loads its idle mask via R28 and the hook overwrites R27.
SCHEDULER72 = VMS_SETUP + """dep -l 1000 c3e00001
dep -l 1008 c3e000b7
dep -l 12e8 a37c1710
dep -l 12ec 47650011
dep -l 12f0 e620000a
dep -l 12f4 a74d0070
dep -l 12f8 a76d0078
dep -l 12fc 6b5a4000
dep -l 1300 c3ffff41
dep -l 1710 1
dep -l 1800 6bfa8001
dep -q 2070 1800
dep R5 1
dep R13 2000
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

# V7.3-1 keeps the idle mask in R24.
SCHEDULER731 = VMS_SETUP + """dep -l 1000 c3e0002e
dep -l 10bc c3e0005a
dep -l 1228 a78dfeb0
dep -l 122c a23c2820
dep -l 1230 f2200224
dep -l 1234 a74dfeb0
dep -l 1238 a31a16f8
dep -l 123c 47050011
dep -l 1240 f63fff9e
dep -l 1244 c3ffff9d
dep -l 16f8 1
dep R5 1
dep R13 2000
dep PC 1000"""

# V7.3-2 and V8.2 normalize the mask-test result with ADDL.
SCHEDULER732 = VMS_SETUP + """dep -l 1000 c3e00028
dep -l 10a4 c3e00062
dep -l 1230 a70dfec8
dep -l 1234 a2f816f8
dep -l 1238 46e50011
dep -l 123c 43f10011
dep -l 1240 f63fff98
dep -l 1244 c3ffff97
dep -l 16f8 1
dep R5 1
dep R13 2000
dep PC 1000"""

SCHEDULER82 = (SCHEDULER732.replace("1000 c3e00028", "1000 c3e00044")
               .replace("10a4 c3e00062", "1114 c3e00046")
               .replace("a70dfec8", "a78dff48").replace("a2f816f8", "a37c5458")
               .replace("46e50011", "47650011").replace("f63fff98", "f63fffb4")
               .replace("c3ffff97", "c3ffffb3").replace("16f8 1", "5458 1"))

# V8.3 verifies an empty run queue. V8.4 also tests the CPU's idle
# bit and a clear wakeup flag.
SCHEDULER83 = VMS_SETUP + """dep -l 1000 c3e00061
dep -l 1188 c3e00297
dep -l 1588 c3e00197
dep -l 1be8 a78dff40
dep -l 1bec a25c2178
dep -l 1bf0 f25ffe65
dep -l 1bf4 a2dc2cc8
dep -l 1bf8 201c2cc8
dep -l 1bfc 42c00532
dep -l 1c00 e65ffe61
dep -l 1c04 c3fffd60
dep -q 1f40 4000
dep -l 6cc8 6cc8
dep R13 2000
dep PC 1000"""

SCHEDULER84 = VMS_SETUP + """dep -l 1000 c3e0017b
dep -l 15f0 c3e0007b
dep -l 17e0 a78f5468
dep -l 17e4 47e03416
dep -l 17e8 4ac50738
dep -l 17ec 47980018
dep -l 17f0 e7000023
dep -l 17f4 a76d0080
dep -l 17f8 a35b0000
dep -l 17fc 2ffe0000
dep -l 1800 e35fff7b
dep -l 1804 c3ffff7a
dep -l 1880 c3ffff5b
dep -q 2080 2400
dep -q 7468 1
dep R13 2000
dep R15 2000
dep PC 1000"""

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


def run(setting, program, after_idle="", mode="set cpu cache=disable"):
    sim = Path(__file__).resolve().parents[2] / "BIN/alpha"
    # Permit immediate idling on the 100 Hz board clock. The run limit also
    # checks that idle never skips the stop event.
    commands = f"""set cpu alphaserver1000-4/266
set cpu {setting}
{mode}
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
    for scheduler in (SCHEDULER10, SCHEDULER151, SCHEDULER61, SCHEDULER62,
                      SCHEDULER70, SCHEDULER71,
                      SCHEDULER72, SCHEDULER73, SCHEDULER73_89_BNE,
                      SCHEDULER73_89_BEQ, SCHEDULER731, SCHEDULER732, SCHEDULER82,
                      SCHEDULER83, SCHEDULER84):
        assert run("idle", scheduler)
        assert not run("noidle", scheduler)
        assert run("idle", scheduler + "\n" + MASKED_INTERRUPT, CHECK_DELIVERY)
    for scheduler in (SCHEDULER73, SCHEDULER73_89_BNE, SCHEDULER73_89_BEQ):
        assert not run("idle", scheduler.replace("dep -l 1700 1", "dep -l 1700 0"))
        # Move the idle mask and its load together. The loop still runs,
        # but the instruction sequence must no longer match.
        assert not run("idle", scheduler.replace("1700", "1704"))
    for scheduler, original, changed in ((SCHEDULER71, "233f0000", "231f0000"),
                                         (SCHEDULER72, "a76d0078", "a76d007c")):
        assert not run("idle", scheduler.replace(original, changed))
        assert run("idle", scheduler, mode="set cpu cache=enable")
    assert not run("idle", SCHEDULER10.replace("dep -l 13d0 1", "dep -l 13d0 0"))
    assert not run("idle", SCHEDULER151.replace("dep -l 16a8 1", "dep -l 16a8 0"))
    assert not run("idle", SCHEDULER731.replace("dep -l 16f8 1", "dep -l 16f8 0"))
    assert not run("idle", SCHEDULER732.replace("dep -l 16f8 1", "dep -l 16f8 0"))
    assert not run("idle", SCHEDULER82.replace("dep -l 5458 1", "dep -l 5458 0"))
    assert not run("idle", SCHEDULER83.replace("dep -l 6cc8 6cc8", "dep -l 6cc8 6ccc"))
    assert not run("idle", SCHEDULER84.replace("dep -q 7468 1", "dep -q 7468 0"))
    assert not run("idle", SCHEDULER84 + "\ndep -l 2400 1")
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
