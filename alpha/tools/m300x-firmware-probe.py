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
    args = parser.parse_args()
    update = args.update.read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "sys.bin").write_bytes(image_body(
            update, 1, b"PELI_SYS", b"SYSTEM_ROM  ", 0x10170))
        (work / "io.bin").write_bytes(image_body(
            update, 4, b"PELI_IO ", b"IO_ROM      ", 0x1010170))
        # The SYS decompressor runs at 4000 and relocates its I/O companion
        # from 44000. Stop at the first native instruction TB miss handler.
        (work / "probe.ini").write_text(
            "set on\non error exit 1\non step ignore\n"
            "set cpu dec3000-m300x\nset cpu 128m\n"
            "load -o sys.bin 4000\nload -o io.bin 44000\ndep pc 4000\n"
            "break 11C3E0\nset noon\nstep 200000000\nset on\nif PC!=11C3E0 exit 1\n"
            "if CPU PALMODE!=1 exit 1\nex pc\nexit 0\n")
        subprocess.run([args.sim.resolve(), "probe.ini"], cwd=work, check=True)


if __name__ == "__main__":
    main()
