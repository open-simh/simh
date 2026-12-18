"""Check Mikasa floppy controller phases and IRQ6 through sparse ISA I/O."""
import subprocess
import sys
import tempfile
from pathlib import Path


def run(simulator):
    commands = ["set on", "on error exit 1", "on step ignore",
                "set cpu alphaserver1000-4/266",
                "dep -m 1000 STL R1,0(R2)", "dep -m 1004 LDL R1,0(R2)"]

    def write(port, value):
        commands.extend((f"dep R2 {0x1C0000000 + port * 32:X}",
                         f"dep R1 {value << (8 * (port & 3)):X}", "dep PC 1000", "step 1"))

    def check(port, value, mask=0xff):
        shift = 8 * (port & 3)
        commands.extend((f"dep R2 {0x1C0000000 + port * 32:X}", "dep PC 1004", "step 1",
                         f"if R1&{mask << shift:X}!={value << shift:X} exit 1"))

    def irq(active):
        check(0x20, 0x40 if active else 0, 0x40)

    def command(*data):
        for i, byte in enumerate(data):
            check(0x3f4, 0x90 if i else 0x80)
            write(0x3f5, byte)

    def result(*data):
        for byte in data:
            check(0x3f4, 0xd0)
            check(0x3f5, byte)
        check(0x3f4, 0x80)

    write(0x20, 0x0a)                       # Read the master PIC request register.
    write(0x3f2, 8)
    irq(False)
    write(0x3f2, 12)
    irq(True)
    for drive in range(4):
        command(8)
        irq(False)
        result(0xc0 | drive, 0)
    command(8)
    result(0x80)
    command(0x80)
    result(0x80)
    write(0x3f4, 2)                         # Rate select does not change MSR.
    command(0x10)
    result(0x90)
    command(3, 0xdf, 2)
    command(0x13, 0, 0x57, 0)
    command(0x12, 0x84)                     # Set drive 0 perpendicular mode.
    command(0x12, 1)                        # Preserve drive bits without OW.
    command(0x0f, 0, 12)
    irq(True)
    command(8)
    result(0x20, 12)
    command(4, 0)
    result(0x28)
    command(0x0e)
    result(12, 0, 0, 0, 0xdf, 2, 0, 5, 0x57, 0)
    command(0xcf, 0, 5)                     # Step toward the spindle.
    command(8)
    result(0x20, 17)
    command(0x8f, 0, 7)
    command(8)
    result(0x20, 10)
    command(0x8f, 0, 15)                    # Stop at track zero.
    command(8)
    result(0x70, 0)
    command(7, 0)
    command(8)
    result(0x20, 0)
    command(4, 0)
    result(0x38)
    command(7, 1)                           # No second drive.
    command(8)
    result(0x71, 0)
    check(0x3f7, 0x80, 0x80)
    command(0x4a, 0)                        # READ ID with no medium.
    irq(True)
    result(0x40, 1, 0, 0, 0, 0, 0)
    irq(False)
    write(0x3f2, 4)
    write(0x3f4, 0x80)                      # Reset with the interrupt gate closed.
    irq(False)
    write(0x3f2, 12)
    irq(True)
    command(8)
    result(0xc0, 0)
    commands.append("exit 0")
    with tempfile.TemporaryDirectory() as work:
        script = Path(work) / "fdc.ini"
        script.write_text("\n".join(commands) + "\n")
        proc = subprocess.run([simulator.resolve(), script], cwd=work, text=True,
                              capture_output=True, timeout=30)
        if proc.returncode or "%SIM-ERROR" in proc.stdout:
            raise RuntimeError(proc.stdout[-1000:] + proc.stderr[-500:])
    print("PASS Mikasa FDC reset, IRQ6, command phases and empty drive")


if __name__ == "__main__":
    run(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / "BIN/alpha")
