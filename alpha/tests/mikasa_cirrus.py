"""Exercise the GD5422 through Alpha load/store instructions and the APECS bus."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[2] / "BIN/alpha")
    parser.add_argument("--screenshot", type=Path, help="verify 800x600 and 640x480 scanout in an SDL build (.bmp)")
    args = parser.parse_args()
    commands = ["set cpu alphaserver1000-4/266",
                "set mikasa VGA=CIRRUS5422", "dep -l 1000 B0220000",  # STL R1,0(R2)
                "dep -l 1004 A0220000"]                               # LDL R1,0(R2)

    def store(addr, value):
        commands.extend((f"dep R2 {addr:X}", f"dep R1 {value:X}", "dep PC 1000", "step 1"))

    def check(addr, expected):
        commands.extend((f"dep R2 {addr:X}", "dep PC 1004", "step 1",
                         f"if R1&FFFFFFFF!={expected:X} exit 1"))

    def io(port):
        return 0x1C0000000 + port * 32

    def out(port, value):
        store(io(port), value << ((port & 3) * 8))

    def indexed(port, index, value):
        store(io(port) + 8, (index | (value << 8)) << ((port & 2) * 8))

    def sparse(addr, mode):
        return 0x200000000 + addr * 32 + mode * 8

    def cursor_position(x, y):
        for reg, pos in ((0x10, x), (0x11, y)):
            indexed(0x3C4, reg | ((pos & 7) << 5), pos >> 3)
            out(0x3C4, reg)                 # index-only writes don't move the cursor
            check(io(0x3C4), reg | ((pos & 7) << 5))
            check(io(0x3C5), (pos >> 3) << 8)

    commands.append("set mikasa VGAROM=test.rom")
    check(sparse(0xC0000, 1), 0xAA55)
    check(sparse(0xC0002, 0), 0x010000)
    store(sparse(0xC0000, 3), 0)
    store(0x3000C0000, 0)
    check(0x3000C0000, 0x01AA55)           # option ROM is read-only on both buses
    check(io(0xC80) + 24, 0x0050A310)
    out(0x3D4, 0x27)
    check(io(0x3D5), 0xFF00)                # locked extended registers
    indexed(0x3C4, 6, 0x12)
    check(io(0x3D5), 0x8C00)
    indexed(0x3D4, 0x27, 0xFF)
    check(io(0x3D5), 0x8C00)                # read-only chip ID

    out(0x3C0, 0x32)                         # enable video and select AR12
    indexed(0x3D4, 0x24, 0)                # writes do not alter the toggle
    check(io(0x3D5), 0x8000)
    indexed(0x3D4, 0x26, 0)
    check(io(0x3D5), 0x3200)
    out(0x3C0, 0x0F)
    out(0x3D4, 0x24)
    check(io(0x3D5), 0)

    # Reset stops the sequencer. Paired attribute writes must still work.
    out(0x3C4, 0)
    check(io(0x3C5), 0x0300)
    indexed(0x3C4, 3, 0x12)
    indexed(0x3C4, 0, 0)
    out(0x3C4, 3)
    check(io(0x3C5), 0)
    out(0x3C0, 0x11)
    out(0x3C0, 0x05)
    check(io(0x3C1), 0x0500)

    # OSF/1 blanks through ARX during reset and starts a fresh pair
    # after release without an intervening input status read.
    out(0x3C2, 0xC3)
    out(0x3C0, 0)
    check(io(0x3D5), 0x8000)
    indexed(0x3C4, 0, 3)
    check(io(0x3D5), 0)
    out(0x3C0, 0x12)
    indexed(0x3C4, 0, 3)                # no edge on a repeated write
    check(io(0x3D5), 0x8000)
    indexed(0x3C4, 0, 1)                # synchronous reset preserves the toggle
    indexed(0x3C4, 0, 3)
    check(io(0x3D5), 0x8000)
    out(0x3C0, 0x07)
    check(io(0x3C1), 0x0700)
    out(0x3C0, 0x20)
    check(io(0x3C0), 0x20)
    out(0x3C0, 0)

    indexed(0x3C4, 7, 0x11)                # 8bpp, linear window at ISA 1 MiB
    store(sparse(0x100000, 3), 0x11223344)
    check(0x300100000, 0x11223344)          # dense/sparse share VRAM
    store(sparse(0x100001, 0), 0xAB00)
    store(sparse(0x100002, 1), 0x98760000)
    check(0x300180000, 0x9876AB44)          # upper 512 KiB wraps
    indexed(0x3C4, 7, 1)
    indexed(0x3CE, 6, 4)
    indexed(0x3CE, 9, 4)
    store(sparse(0xA0000, 3), 0x543210)
    indexed(0x3CE, 0x0B, 1)                # two 32 KiB windows
    indexed(0x3CE, 0x0A, 4)
    check(sparse(0xA8000, 3), 0x543210)
    indexed(0x3C4, 7, 0x11)
    check(0x300104000, 0x543210)
    indexed(0x3CE, 7, 0xEE)
    out(0x3C4, 7)
    check(io(0x3C5), 0x1100)                # register banks are independent

    out(0x3C8, 1)
    for value in (63, 0, 0, 0, 0, 63):
        out(0x3C9, value)
    out(0x3C7, 1)
    for value in (63, 0, 0, 0, 0, 63):
        check(io(0x3C9), value << 8)
    indexed(0x3C4, 0x12, 2)
    for index, rgb in ((0, (0, 63, 0)), (15, (63, 0, 63))):
        out(0x3C8, index)
        for value in rgb:
            out(0x3C9, value)
        out(0x3C7, 0xF0 | index)            # extended colours alias on low nibble
        for value in rgb:
            check(io(0x3C9), value << 8)
    indexed(0x3C4, 0x12, 1)
    out(0x3C7, 0)
    for _ in range(3):
        check(io(0x3C9), 0)                 # normal entry 0 is still black
    cursor_position(3, 2)
    if args.screenshot:
        for index, value in ((1, 99), (7, 0x40), (0x12, 0x57),
                             (0x13, 101), (0x0D, 1)):
            indexed(0x3D4, index, value)
        check(io(0x3D4), 0x0D)
        out(0x3C0, 0x20)
        store(0x300100004, 1)               # display start is 4 bytes into VRAM
        store(0x300100000 + 4 + 808, 2)     # pitch is independent of visible width
        out(0x3C8, 0xFF)
        for value in (63, 63, 0):
            out(0x3C9, value)
        store(0x300100000 + 4 + 2 * 808, 2 << 24)
        indexed(0x3C4, 0x13, 61)
        store(0x30017FD00, 0x30)            # 32x32: ink, then mask 128 bytes later
        store(0x30017FD80, 0x50)
        commands.extend(("dep -l 1100 C3FFFFFF", "dep PC 1100",
                         "set runlimit 1000000 instructions", "go",
                         "screenshot scanout.bmp", "set runlimit 1000000 instructions"))
        indexed(0x3C4, 0x12, 5)
        cursor_position(797, 598)
        indexed(0x3C4, 0x13, 63)            # low two bits ignored for 64x64
        store(0x30017FC10, 0x20)
        store(0x30017FC18, 0x70)            # last scanline, third bit at x=799
        commands.extend(("dep PC 1100", "set runlimit 1000000 instructions", "go",
                         "screenshot cursor64.bmp", "set runlimit 1000000 instructions"))
        # Switch to the Digital UNIX packed mode with the cursor off screen.
        for index, value in ((1, 79), (7, 0x3E), (0x12, 0xDF), (0x13, 80)):
            indexed(0x3D4, index, value)
        store(0x300100000 + 4 + 640, 2)
        commands.extend(("dep PC 1100", "set runlimit 1000000 instructions", "go",
                         "screenshot vga.bmp"))
    commands.append("exit 0")
    with tempfile.TemporaryDirectory() as work:
        rom = bytearray(512)
        rom[:3] = bytes((0x55, 0xAA, 1))   # one block, zero checksum
        (Path(work) / "test.rom").write_bytes(rom)
        script = Path(work) / "cirrus.ini"
        script.write_text("\n".join(commands) + "\n")
        result = subprocess.run([args.sim.resolve(), script], capture_output=True,
                                text=True, timeout=60, cwd=work)
        if result.returncode or "%SIM-ERROR" in result.stdout:
            raise RuntimeError(result.stdout[-2000:] + result.stderr[-500:])
        if args.screenshot:
            bmp = (Path(work) / "scanout.bmp").read_bytes()
            bmp64 = (Path(work) / "cursor64.bmp").read_bytes()
            vga = (Path(work) / "vga.bmp").read_bytes()
    if args.screenshot:
        assert bmp[:2] == b"BM"
        offset, = struct.unpack_from("<I", bmp, 10)
        width, height = struct.unpack_from("<ii", bmp, 18)
        bits, = struct.unpack_from("<H", bmp, 28)
        assert (width, abs(height)) == (800, 600) and bits in (24, 32)
        pitch = ((width * bits + 31) // 32) * 4
        def pixel(image, x, y):
            pos = offset + (height - 1 - y if height > 0 else y) * pitch + x * (bits // 8)
            return image[pos:pos + 3]

        assert pixel(bmp, 0, 0) == b"\0\0\xff"
        assert pixel(bmp, 0, 1) == b"\xff\0\0"
        assert [pixel(bmp, x, 2) for x in range(3, 7)] == [
            b"\xff\0\0", b"\0\xff\0", b"\0\xff\xff", b"\xff\0\xff"]
        assert pixel(bmp64, 4, 2) == b"\0\0\0"      # old cursor was erased
        assert pixel(bmp64, 0, 599) == b"\0\0\0"
        assert pixel(bmp64, 798, 599) == b"\0\xff\0"
        assert pixel(bmp64, 799, 599) == b"\xff\0\xff"
        width, height = struct.unpack_from("<ii", vga, 18)
        assert (width, abs(height)) == (640, 480)
        pitch = ((width * bits + 31) // 32) * 4
        assert pixel(vga, 0, 0) == b"\0\0\xff"
        assert pixel(vga, 0, 1) == b"\xff\0\0"
        args.screenshot.write_bytes(bmp)
    print("PASS Mikasa Cirrus GD5422")


if __name__ == "__main__":
    main()
