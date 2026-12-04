"""Run the DEC 3000 V7.0 firmware after the initial serial ROM copy."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile


def image_body(update, width, module, name, descriptor):
    header = bytes((width, 4, 16, 1, 0x55, 0, 0xaa, 0xff))
    header += b"V7.0    DEC     " + module + b"ALPH"
    start = 0
    while (pos := update.find(header, start)) >= 0:
        start = pos + 1
        if pos + 64 > len(update):
            break
        kind, length = struct.unpack_from("<II", update, pos + 40)
        if kind != descriptor or update[pos + 48:pos + 60] != name:
            continue
        end = pos + 60 + length
        if length <= 4 or length % 4 or end > len(update):
            raise ValueError(f"invalid {module!r} object length")
        # Skip the object's leading firmware metadata word.
        return update[pos + 64:end]
    raise ValueError(f"missing V7.0 {module!r} object")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("update", type=Path, help="DEC m300_v7_0.btp update")
    parser.add_argument("--sim", type=Path, default=Path("BIN/alpha"))
    parser.add_argument("--console", action="store_true",
                        help="leave the firmware running on the SIMH terminal")
    args = parser.parse_args()
    update = args.update.read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "sys.bin").write_bytes(image_body(
            update, 1, b"PELI_SYS", b"SYSTEM_ROM  ", 0x10170))
        (work / "io.bin").write_bytes(image_body(
            update, 4, b"PELI_IO ", b"IO_ROM      ", 0x1010170))
        # The SYS decompressor runs at 4000 and relocates its I/O companion
        # from 44000. R20 carries the SROM memory size in MB. The console
        # reserves the first 2 MB, then builds a bitmap for the remaining pages.
        setup = (
            "set on\non error exit 1\non step ignore\n"
            "set cpu dec3000-m300x\nset cpu 128m\n"
            "load -o sys.bin 4000\nload -o io.bin 44000\ndep r20 80\ndep pc 4000\n")
        checks = (
            "break 68650\nset noon\nstep 200000000\nset on\nif PC!=68650 exit 1\n"
            "if CPU R6!=3F00 exit 1\nif CPU R3!=0 exit 1\nex pc\n"
            "nobreak 68650\nbreak 9C074\nset noon\nstep 200000000\nset on\n"
            "if PC!=9C074 exit 1\nnobreak 9C074\nstep 80000\n"
            # On cold start V7.0 writes the documented battery-check signature.
            "if M300X NVR[16]!=55 exit 1\nif M300X NVR[17]!=AA exit 1\n"
            "if M300X NVR[18]!=33 exit 1\nif M300X NVR[19]!=0F exit 1\n"
            "ex M300X NVR[16],NVR[17],NVR[18],NVR[19]\n"
            'expect "System conducting power up tests" exit 0\n'
            "step 500000000\nexit 1\n")
        (work / "probe.ini").write_text(setup + ("go\n" if args.console else checks))
        subprocess.run([args.sim.resolve(), "probe.ini"], cwd=work, check=True)


if __name__ == "__main__":
    main()
