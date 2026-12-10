"""Test DEC 3000/300 LANCE descriptor DMA, packet loopback and interrupts."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import zlib


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    args = parser.parse_args()
    base = 0x20000
    ldp, slot = 0x1A0040020, 0x1A0040160
    ssr, imr, tc_ir = 0x1A0040100, 0x1A0040120, 0x1E0000000
    esar, rdp, rap = 0x1A0080000, 0x1A00C0000, 0x1A00C0004
    commands = [
        "set on", "on error exit 1", "on step ignore",
        "set cpu dec3000-m300x", "set cpu 32m",
        "set lance mac=08:00:2B:11:22:33",
        # Physical HW_ST R2,0(R1), then physical HW_LD R3,0(R1).
        "dep -q 1000 6C6180007C418000",
        "dep -q 1010 6C6190007C419000",  # HW_STQ, HW_LDQ
    ]

    def write(address, value):
        commands.extend((f"dep r1 {address:X}", f"dep r2 {value:X}", "dep pc 1000", "step 1"))

    def sparse_write(address, value, enables):
        sparse = 0x1B0000000 + ((address - 0x1A0000000) * 2)
        commands.extend((f"dep r1 {sparse:X}", f"dep r2 {(enables << 32) | value:X}",
                         "dep pc 1010", "step 1"))

    def read(address, expected, quad=False):
        if not quad and expected & (1 << 31):
            expected |= 0xFFFFFFFF00000000  # HW_LDL sign-extends.
        commands.extend((
            f"dep r1 {address:X}", "dep pc 1014" if quad else "dep pc 1004", "step 1",
            f"if CPU R3!={expected:X} echo Unexpected value at {address:X}",
            f"if CPU R3!={expected:X} exit 1",
        ))

    def words(address, values):
        for index, value in enumerate(values):
            write(base + address * 2 + index * 4, value)

    def put_csr(index, value):
        sparse_write(rap, index, 3)
        sparse_write(rdp, value, 3)

    # Firmware station-address ROM, checksum and repeated test pattern.
    for index, expected in ((0, 8), (2, 0x2b), (5, 0x33), (6, 0x98), (7, 0x55),
                            (8, 0x55), (15, 8), (18, 0x2b), (31, 0xaa)):
        read(esar + index * 4, expected)
    read(esar + 8, 0x000000110000002b, quad=True)
    read(0x1B0100010, 0x0000002b0000002b, quad=True)
    write(ssr, 0x10100)
    write(slot, 3)
    sparse_write(ldp, 0x13572468, 0)
    sparse_write(ldp, 0x78000011, 9)
    read(ldp, 0x78572411)
    sparse_write(ldp, base << 3, 15)
    write(imr, 0x100)
    words(0x100, (0x44, 8, 0x112b, 0x3322, 0, 0, 0, 0, 0x200, 0x2000, 0x300, 0x2000))
    words(0x200, (0x608, 0x8000, 0xffe0, 0))
    words(0x208, (0x628, 0x8000, 0xffc0, 0))
    words(0x300, (0x408, 0x8200, 0xfff0, 0))
    words(0x308, (0x418, 0x8100, 0xfff0, 0))
    # The DEC firmware also starts packets at a LANCE address ending in 8.
    # The first word of each new burst supplies its own physical starting address.
    frame = bytes.fromhex("08002b11223308002b4455660800") + bytes(range(18))
    wire = frame + zlib.crc32(frame).to_bytes(4, "little")

    def packet_address(address, offset):
        return base + address * 2 + offset // 16 * 32 + offset % 16

    for offset in range(0, len(frame), 4):
        write(packet_address(0x408, offset), int.from_bytes(frame[offset:offset+4], "little"))
    # Sentinel in an unused 16-byte gap in the receive buffer.
    write(base + 0x608 * 2 + 16, 0x13572468)
    put_csr(1, 0x100)
    read(rdp, 0x0000000100000100, quad=True)
    put_csr(0, 0x41)
    read(rdp, 0x1c1)
    read(tc_ir, 0x10)
    write(rdp, 0x142)  # acknowledge IDON and start
    read(tc_ir, 0)
    write(rdp, 0x48)   # TX demand with interrupts enabled
    read(rdp, 0x6f3)
    read(tc_ir, 0x10)
    for address, expected in ((0x202, 0x200), (0x20a, 0x100), (0x20e, len(wire)),
                              (0x302, 0x200), (0x30a, 0x100)):
        read(base + address * 2, expected)
    for offset in range(0, len(wire), 4):
        read(packet_address(0x608, offset), int.from_bytes(wire[offset:offset+4], "little"))
    read(base + 0x608 * 2 + 16, 0x13572468)
    sparse_write(rdp, 0x600, 2)  # acknowledge RINT/TINT, leave INEA unchanged
    read(tc_ir, 0)
    read(rdp, 0x73)
    # OSF/1 restarts the initialized rings without issuing a second INIT.
    write(rdp, 4)
    read(rdp, 4)
    words(0x200, (0x608, 0x8000, 0xffe0, 0))
    words(0x208, (0x628, 0x8000, 0xffc0, 0))
    words(0x300, (0x408, 0x8200, 0xfff0, 0))
    words(0x308, (0x418, 0x8100, 0xfff0, 0))
    write(rdp, 0x42)
    write(rdp, 0x48)
    read(rdp, 0x6f2)
    read(base + 0x20e * 2, len(wire))
    # A DMA to absent RAM stops the chip and drops IOASIC's DMA enable.
    # Clearing the CSR error and the latched IOASIC error are independent.
    write(rdp, 4)
    write(ldp, 0x80000000)
    write(imr, 0x10000)
    write(rdp, 0x41)
    read(tc_ir, 0x10)
    read(ssr, 0x100)
    write(rdp, 0x840)
    read(tc_ir, 0x10)
    write(ssr + 0x10, 0xfffeffff)
    read(tc_ir, 0)
    commands.append("exit 0")
    with tempfile.TemporaryDirectory() as work:
        (Path(work) / "test.ini").write_text("\n".join(commands) + "\n")
        subprocess.run([args.sim.resolve(), "test.ini"], cwd=work, stdin=subprocess.DEVNULL, check=True, timeout=15)


if __name__ == "__main__":
    main()
