"""Exercise both Mikasa 8042 ports and their PIC interrupts through Alpha I/O."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[2] / "BIN/alpha")
    args = parser.parse_args()
    commands = ["set cpu alphaserver1000-4/266",
                "dep -l 1000 B0220000",    # STL R1,0(R2)
                "dep -l 1004 A0220000"]    # LDL R1,0(R2)

    def sparse(port):
        return 0x1C0000000 + port * 32

    def write(port, value):
        commands.extend((f"dep R2 {sparse(port):X}", f"dep R1 {value << (8 * (port & 3)):X}",
                         "dep PC 1000", "step 1"))

    def check(address, expected):
        commands.extend((f"dep R2 {address:X}", "dep PC 1004", "step 1",
                         f"if R1&FFFFFFFF!={expected:X} echo Read {address:X}: expected {expected:X}; ex R1; exit 1"))

    def reply(values, aux=False):
        for value in values:
            check(sparse(0x64), 0x25 if aux else 0x05)  # AUX and output-buffer-full
            check(sparse(0x60), value)

    def mouse(command):
        write(0x64, 0xD4)
        write(0x60, command)

    write(0x60, 0xF2)
    mouse(0xFF)                           # queue both devices before reading port 60
    reply([0xFA, 0xAB, 0x83])
    reply([0xFA, 0xAA, 0x00], aux=True)
    check(sparse(0x64), 0x04)
    write(0x64, 0xA7)                     # SRM inhibits AUX after its probe
    mouse(0xF2)
    reply([0xFA, 0x00], aux=True)
    write(0x64, 0x20)
    reply([0])                            # transmitting to AUX released its clock

    for command_byte, set_id in ((0x00, 2), (0x40, 0x41)):
        write(0x64, 0x60)                 # 8042 command byte, translation off/on
        write(0x60, command_byte)
        write(0x60, 0xF0)
        reply([0xFA])
        write(0x60, 0)
        reply([0xFA, set_id])

    write(0x64, 0x60)
    write(0x60, 0)
    for data in (0xF0, 3, 0xF6, 0xF0, 0): # SRM selects set 3 then restores key types
        write(0x60, data)
        reply([0xFA])
    reply([3])

    write(0x21, 0xF9)                     # unmask only IRQ1 and slave cascade
    write(0xA1, 0xEF)                     # unmask IRQ12 on the slave
    write(0x64, 0x60)
    write(0x60, 0x03)                     # enable both 8042 interrupts
    write(0x60, 0xEE)                     # one keyboard byte, then two AUX bytes
    mouse(0xF2)
    check(sparse(0xA0), 0)                # pending AUX data is behind keyboard byte
    for value, vector in ((0xEE, 1), (0xFA, 12), (0x00, 12)):
        check(0x1B0000000, vector)        # each new output byte raises an edge
        reply([value], aux=vector == 12)
        if vector == 12:
            write(0xA0, 0x20)
        write(0x20, 0x20)
    check(sparse(0x64), 0x04)
    check(0x1B0000000, 7)                 # spurious IACK: FIFO empty
    commands.append("exit 0")

    with tempfile.TemporaryDirectory() as work:
        script = Path(work) / "ps2.ini"
        script.write_text("\n".join(commands) + "\n")
        result = subprocess.run([args.sim.resolve(), script], capture_output=True,
                                text=True, timeout=60, cwd=work)
        if result.returncode or "%SIM-ERROR" in result.stdout:
            raise RuntimeError(result.stdout[-2000:] + result.stderr[-500:])
    print("PASS Mikasa PS/2 keyboard, mouse and IRQ sequencing")


if __name__ == "__main__":
    main()
