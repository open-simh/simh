"""Exercise a disk read through guest accesses to the M300X TCDS and 53C94."""

import argparse
from pathlib import Path
import subprocess
import tempfile


CIR = 0x180040000
IMER = CIR + 4
SDA = 0x180041000
DIC = SDA + 4
DUD0 = SDA + 8
DUD1 = SDA + 12
ESP = 0x180080000
TC_IR = 0x1E0000000


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    parser.add_argument("--m400", action="store_true", help="exercise the Model 400 with SCSI scatter/gather")
    args = parser.parse_args()
    commands = [
        "set on", "on error exit 1", "on step ignore",
        "set cpu dec3000-m400" if args.m400 else "set cpu dec3000-m300x", "set cpu 32m",
        "attach -r tcds3 disk.img",
        "set tcds5 rrd42", "attach tcds5 optical.img", "reset all",
        # Physical HW_ST R2,0(R1), followed by physical HW_LD R3,0(R1).
        "dep -q 1000 6C6180007C418000",
        # A self-branch lets the ESP complete a bus sequence asynchronously.
        "dep -l 1008 C3FFFFFF",
    ]

    def bus_address(address):
        if args.m400 and 0x180000000 <= address < 0x180100000:
            return address + 0x40000000
        return address

    def write(address, value):
        address = bus_address(address)
        commands.extend((f"dep r1 {address:X}", f"dep r2 {value:X}", "dep pc 1000", "step 1"))

    def read(address, expected):
        if args.m400 and address == TC_IR:
            address = 0x1D4800000
            expected <<= 3
        address = bus_address(address)
        commands.extend((
            f"dep r1 {address:X}", "dep pc 1004", "step 1",
            f"if CPU R3!={expected:X} echo Unexpected value at {address:X}",
            f"if CPU R3!={expected:X} exit 1",
        ))

    def wait_for_esp():
        commands.extend(("dep pc 1008", "step 20001"))

    def command(value):
        write(ESP + 12, value)
        wait_for_esp()

    def select(cdb):
        for byte in (0x80, *cdb):
            write(ESP + 8, byte)
        command(0x42)
        read(ESP + 20, 0x18)

    def complete(status=0):
        command(0x11)
        read(ESP + 20, 8)
        read(ESP + 8, status)
        read(ESP + 8, 0)
        command(0x12)
        read(ESP + 20, 0x20)

    def read_data(address, count):
        write(SDA, address >> 2)
        write(DIC, 0x80 | (address & 3))
        write(ESP, count)
        write(ESP + 4, 0)
        command(0x90)
        read(ESP + 20, 0x10)

    # The dual TCDS exposes both ASIC register sets on the single-bus 300X.
    write(SDA + 0x100, 0x76543210)
    read(SDA + 0x100, 0x76543210)
    read(SDA, 0)
    write(DIC + 0x100, 0x1234)
    read(DIC + 0x100, 0x34)
    for bank in (0x1800C0000, 0x1800C0100):
        write(bank + 0x7C, 0x12345678)
        read(bank + 0x7C, 0x12345678)
    write(CIR, 0xFFFF0C00)
    write(CIR, 0xFFFF0800)
    read(0x1800C007C, 0)
    read(0x1800C017C, 0x12345678)
    write(CIR, 0xFFFF0400)
    read(0x1800C017C, 0)
    # A target-mode command while disconnected is rejected by the ESP
    # itself. Check status before any bus completion could have fired.
    write(IMER, 0)
    write(ESP + 12, 0x25)
    read(ESP + 16, 0x80)
    read(CIR, 0x000004F0)
    read(ESP + 20, 0x40)
    read(ESP + 16, 0)
    # Enable the ASIC latch first and unmask the pending request later.
    write(IMER, 4)
    write(ESP + 12, 0x10)
    read(CIR, 0x000404F0)
    read(TC_IR, 0)
    write(IMER, 0x00040004)
    read(TC_IR, 8)
    read(ESP + 20, 0x40)
    write(CIR, 0xFFFB0400)
    wait_for_esp()
    read(TC_IR, 0)
    read(ESP + 20, 0)
    write(ESP + 32, 7)
    # A local rejection must leave an outstanding selection timeout intact.
    write(ESP + 16, 4)
    write(ESP + 12, 0x41)
    write(ESP + 12, 0x25)
    read(ESP + 20, 0x40)
    write(CIR, 0xFFFB0400)
    read(TC_IR, 0)
    wait_for_esp()
    read(TC_IR, 8)
    read(ESP + 20, 0x20)
    write(CIR, 0xFFFB0400)
    write(ESP + 16, 3)
    # IDENTIFY followed by a one-block READ(6) CDB in the ESP FIFO.
    for byte in (0x80, 8, 0, 0, 0, 1, 0):
        write(ESP + 8, byte)
    write(ESP + 12, 0x42)
    read(TC_IR, 0)
    wait_for_esp()
    read(ESP + 16, 0x81)
    read(TC_IR, 8)
    # Acknowledge the ASIC before reading the controller interrupt.
    # The 53C94 still asserts its line until the interrupt register is read.
    write(CIR, 0xFFFB0400)
    read(CIR, 0x000404F0)
    read(TC_IR, 8)
    read(ESP + 20, 0x18)
    write(CIR, 0xFFFB0400)
    read(TC_IR, 0)

    # Issue Transfer Information before enabling DMA, as OS drivers may do.
    # This unaligned DMA crosses an 8-KB boundary in the same ESP command.
    if args.m400:
        # Map adjacent DMA pages to nonadjacent physical pages.
        write(0x1D5000008, 0x800010)
        write(0x1D5000010, 0x800050)
        write(0x1C2000000, 1 << 18)
    write(SDA, 0x3FFC >> 2)
    write(DIC, 0x81)
    write(ESP, 0)
    write(ESP + 4, 2)
    write(ESP + 12, 0x90)
    read(TC_IR, 0)
    write(CIR, 0xFFFF0500)
    wait_for_esp()
    read(ESP + 16, 0x93)
    read(0x3FFC, 0)
    read(0xA000 if args.m400 else 0x4000, 0x06050403)
    read(0xA1F8 if args.m400 else 0x41F8, 0xFFFFFFFFFEFDFCFB)
    read(DUD0, 0x0201000E)
    read(DUD1, 0x010000FF)
    read(SDA, 0x41FC >> 2)
    read(ESP + 20, 0x10)

    complete()
    # Send IDENTIFY and TEST UNIT READY by DMA while selecting the target.
    commands.append("dep -q 2400 80")
    write(SDA, 0x2400 >> 2)
    write(DIC, 0)
    write(ESP, 7)
    write(ESP + 4, 0)
    command(0xC2)
    read(ESP + 16, 0x93)
    read(ESP + 20, 0x18)
    complete()

    # READ CAPACITY reports the last LBA of the one-sector image and block size.
    select((0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    read_data(0x2600, 8)
    read(0x2600, 0)
    read(0x2604, 0x00020000)
    complete()

    # Tru64 probes the supported VPD pages before using the disk. An
    # unsupported EVPD request must not return standard INQUIRY data.
    for page in (0, 0x80):
        select((0x12, 1, page, 0, 0xFF, 0))
        read(ESP + 16, 0x13)
        complete(status=2)
        select((3, 0, 0, 0, 18, 0))
        read_data(0x2600, 18)
        read(0x2600, 0x000500F0)  # ILLEGAL REQUEST
        read(0x260C, 0x24)        # INVALID FIELD IN CDB
        complete()

    select((0x12, 0, 0, 0, 36, 0))
    read_data(0x2600, 36)
    read(0x2600, 0x02020000)
    read(0x2610, 0x36325A52)  # RZ26
    complete()

    # Both mode parameter headers advertise the read-only disk.
    select((0x1A, 0, 0, 0, 12, 0))
    read_data(0x2600, 12)
    read(0x2600, 0x0880000B)
    complete()
    select((0x5A, 0, 0, 0, 0, 0, 0, 0, 16, 0))
    read_data(0x2600, 16)
    read(0x2600, 0xFFFFFFFF80000F00)
    complete()

    # Each protected write enters status without requesting a data-out phase.
    # REQUEST SENSE reports DATA PROTECT / WRITE PROTECTED.
    for cdb in ((0x0A, 0, 0, 0, 1, 0), (0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0)):
        select(cdb)
        read(ESP + 16, 0x13)
        complete(status=2)
        select((3, 0, 0, 0, 18, 0))
        read_data(0x2600, 18)
        read(0x2600, 0x000700F0)
        read(0x260C, 0x27)
        complete()

    # The CD-ROM shares the bus with the fixed disk. INQUIRY must still
    # report removable optical media after reset, even without ATTACH -R.
    write(ESP + 16, 5)
    select((0x12, 0, 0, 0, 36, 0))
    read_data(0x2600, 36)
    read(0x2600, 0x02028005)
    read(0x2610, 0x34445252)  # RRD4
    complete()

    # Single-session information, using both the legacy and MMC formats.
    for fmt, control in ((0, 0x40), (1, 0)):
        select((0x43, 0, fmt, 0, 0, 0, 0, 0, 12, control))
        read_data(0x2600, 12)
        read(0x2600, 0x01010A00)
        read(0x2604, 0x00011400)
        read(0x2608, 0)
        complete()

    # The 2048-byte test CD spans four logical blocks but only one frame.
    select((0x43, 0, 0, 0, 0, 0, 1, 0, 20, 0))
    read_data(0x2600, 20)
    read(0x2600, 0x01011200)
    read(0x2604, 0x00011400)
    read(0x260C, 0x00AA1400)
    read(0x2610, 0x04000000)
    complete()
    select((0x43, 2, 0, 0, 0, 0, 0xAA, 0, 12, 0))
    read_data(0x2600, 12)
    read(0x2600, 0x01010A00)
    read(0x2604, 0x00AA1400)
    read(0x2608, 0x01020000)  # 00:02:01
    complete()

    # The header reports the full length even when the host only requests it.
    select((0x43, 0, 0, 0, 0, 0, 0, 0, 4, 0))
    read_data(0x2600, 4)
    read(0x2600, 0x01011200)
    complete()
    select((0x43, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    complete()
    select((0x43, 0, 0, 0, 0, 0, 2, 0, 12, 0))
    complete(status=2)
    select((0x0A, 0, 0, 0, 1, 0))
    read(ESP + 16, 0x13)
    complete(status=2)
    # A two-byte-aligned READ CAPACITY splits the last LBA (0x10003)
    # between DUD0 and RAM. Software must merge both partial longwords.
    commands.extend(("detach tcds5", "attach -r tcds5 large.img",
                     "dep -l 2680 11223344", "dep -l 2688 55667788"))
    select((0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    read_data(0x2682, 8)
    read(DUD0, 0x0100000C)
    read(0x2680, 0x11223344)
    read(0x2684, 0x00000300)
    read(0x2688, 0x55667788)
    read(DUD1, 0x03000002)
    read(SDA, 0x2688 >> 2)
    complete()

    commands.extend(("detach tcds5", "set tcds5 rz26l", "attach -e tcds5 writable.img"))
    select((0x12, 0, 0, 0, 36, 0))
    read_data(0x2600, 36)
    read(0x2600, 0x02020000)
    complete()
    select((0x1A, 0, 0, 0, 12, 0))
    read_data(0x2600, 12)
    read(0x2600, 0x0800000B)
    complete()

    # OSF flushes then writes a NOP before probing each SCSI ID.
    # An unread FIFO completion must not leak into selection timeout.
    write(ESP + 12, 0x01)
    read(ESP + 20, 0x08)
    write(ESP + 12, 0x01)
    write(ESP + 12, 0x00)
    write(ESP + 16, 4)
    command(0x41)
    read(ESP + 20, 0x20)
    # Firmware uses the TCDS prefetch interrupt and reads the ESP snapshot
    # after acknowledging CIR. The prefetch already consumed ESP_INTR.
    write(CIR, 0xFFFB0500)
    write(IMER, 0x00100010)
    write(DIC, 0)
    command(0x41)
    read(CIR, 0x001005F0)
    read(TC_IR, 8)
    read(ESP + 20, 0)
    write(CIR, 0xFFEF0500)
    read(TC_IR, 0)
    read(DIC, 0x20009000)

    # Resetting the controller cancels a completion already in flight.
    write(ESP + 12, 0x41)
    write(ESP + 12, 0x02)
    wait_for_esp()
    read(TC_IR, 0)
    read(ESP + 20, 0)
    commands.append("exit 0")

    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        (path / "disk.img").write_bytes(bytes(range(256)) * 2)
        (path / "optical.img").write_bytes(bytes(2048))
        with (path / "large.img").open("wb") as image:
            image.truncate(0x10004 * 512)
        (path / "writable.img").write_bytes(bytes(4096))
        (path / "test.ini").write_text("\n".join(commands) + "\n")
        subprocess.run([args.sim.resolve(), "test.ini"], cwd=path, check=True)


if __name__ == "__main__":
    main()
