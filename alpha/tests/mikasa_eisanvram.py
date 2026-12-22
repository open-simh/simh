"""Check the Mikasa EISA EEPROM through the guest's banked I/O ports."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def write(port, value):
    address = 0x1C0000000 + port * 32
    return [f"dep R2 {address:X}", f"dep R1 {value << (8 * (port & 3)):X}",
            "dep PC 1000", "step 1"]


def check(port, value):
    address = 0x1C0000000 + port * 32
    return [f"dep R2 {address:X}", "dep PC 1004", "step 1",
            f"if R1&FFFFFFFF!={value << (8 * (port & 3)):X} exit 1"]


def run(simulator, root, commands):
    script = root / "test.ini"
    script.write_text("\n".join(["set cpu alphaserver1000-4/266", "set mikasa VGA=CIRRUS5422",
                                 "dep -l 1000 B0220000", "dep -l 1004 A0220000",
                                 *commands, "exit 0"]) + "\n")
    result = subprocess.run([simulator, script], cwd=root, capture_output=True,
                            text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[2] / "BIN/alpha")
    sim = parser.parse_args().sim.resolve()
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        image = root / "ecu.bin"
        select = "set mikasa eisanvram=ecu.bin"
        run(sim, root, [select])
        before = image.read_bytes()
        assert len(before) == 8192 and b"DEC5000\0" in before[0x280:0x400]
        for start, end in ((0, 0xBF8), (0xBFC, 0xFFC), (0x1000, 0x17FC)):
            assert sum(before[start:end]) == int.from_bytes(before[end:end+4], "little")
        # Slot zero is the system board, even with its VGA function disabled.
        for mode in ("DISABLED", "ENABLED", "CIRRUS5422"):
            filename = mode + ".bin"
            run(sim, root, ["set mikasa VGA=" + mode, "set mikasa eisanvram=" + filename,
                            *check(0xC80, 0x10), *check(0xC81, 0xA3),
                            *check(0xC82, 0x50), *check(0xC83, 0), *check(0x1C80, 0xFF)])
            data = (root / filename).read_bytes()
            packed = iter(data[0x1000:0x17FC])
            slot = bytearray()
            for byte in packed:
                if byte:
                    slot.append(byte)
                else:
                    count = next(packed)
                    if not count:
                        break
                    slot.extend(bytes(count))
            assert len(slot) == 31 + 8 * 320
            video = slot[-320:]
            assert video[35:39] == b"VID\0"
            if mode == "CIRRUS5422":
                assert data == before and video[34] == 0x13
            else:
                assert video[8] == 1 and video[34] == 0x81
                assert not any(video[115:])
        # A new EEPROM reserves ISA audio resources only when WSS is enabled.
        run(sim, root, ["set wss enabled", "set mikasa eisanvram=audio.bin",
                        *check(0x1C80, 0xFF)])
        audio = (root / "audio.bin").read_bytes()
        assert b"SIM0001\0" in audio[0x280:0x400]
        assert b"SIM0001\0" not in before[0x280:0x400]
        start = 0x1000 + int.from_bytes(audio[62:64], "little")
        records = iter(audio[start:0x17FC])
        config = bytearray()
        for byte in records:
            if byte:
                config.append(byte)
            else:
                count = next(records)
                if not count:
                    break
                config.extend(bytes(count))
        assert len(config) == 31 + 320
        assert config[20] == 0x40               # unreadable slot ID
        assert config[31+178] == 0x29           # level-triggered IRQ 9
        assert config[31+192:31+196] == bytes((0x80, 0, 1, 0))
        assert config[31+200:31+206] == bytes((0x87, 0x04, 0x06, 3, 0x88, 0x03))
        for start, end in ((0, 0xBF8), (0x1000, 0x17FC)):
            assert sum(audio[start:end]) == int.from_bytes(audio[end:end+4], "little")
        run(sim, root, ["set wss enabled", select])
        assert image.read_bytes() == before     # keep an existing ECU configuration
        # The last byte on page 31 and the same offset on page 0 are distinct.
        exercise = [*write(0xC00, 31), *write(0x8FF, 0x5C), *write(0xC00, 0),
                    *write(0x8FF, 0xA6), *write(0xC00, 31), "reset mikasa",
                    *check(0xC00, 0), *check(0x8FF, 0xA6), *write(0xC00, 31),
                    *check(0x8FF, 0x5C)]
        run(sim, root, exercise)  # memory-only EEPROM survives RESET too
        run(sim, root, [select, *exercise])
        expected = bytearray(before)
        expected[0xFF], expected[0x1FFF] = 0xA6, 0x5C
        assert image.read_bytes() == expected
        for size in (128, 8193):
            bad = root / "bad.bin"
            bad.write_bytes(b"X" * size)
            output = run(sim, root, [select, *check(0x8FF, 0xA6), *write(0xC00, 31),
                                     *check(0x8FF, 0x5C), "set noon",
                                     "set mikasa eisanvram=bad.bin",
                                     *write(0x8FE, 0x71)])
            assert "must be 8192 bytes" in output, output
            assert bad.read_bytes() == b"X" * size
            expected[0x1FFE] = 0x71
            assert image.read_bytes() == expected
        image.write_bytes(bytes(8192))
        run(sim, root, [select, "reset mikasa"])
        assert image.read_bytes() == bytes(8192)
    print("PASS Mikasa EISA NVRAM reset, cold start and image selection")


if __name__ == "__main__":
    main()
