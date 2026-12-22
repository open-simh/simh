"""Check WSS DMA playback, interrupt acknowledgement and host PCM bytes."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[2] / "BIN/alpha")
    parser.add_argument("--es40", action="store_true", help="use ES40 ISA I/O and DMA")
    args = parser.parse_args()
    if args.es40:
        # Map low ISA DMA addresses through a direct window on hose 0.
        commands = ["set cpu es40", "set cpu 256m", "reset es40", "set wss enabled",
                    "dep r1 1", "dep r2 80180000000", "dep -l 0FFC 7C221000",
                    "dep pc FFC", "step 1", "dep dmapen 0",
                    "dep -l 1000 38220000", "dep -l 1004 28220000"]
    else:
        commands = ["set cpu alphaserver1000-4/266", "set wss enabled",
                    "dep -l 1000 B0220000", "dep -l 1004 A0220000"]

    def port_io(port):
        if args.es40:
            return 0x801FC000000 + port
        return 0x1C0000000 + port * 32

    def write(port, value):
        shifted = value if args.es40 else value << ((port & 3) * 8)
        commands.extend((f"dep R2 {port_io(port):X}", f"dep R1 {shifted:X}",
                         "dep PC 1000", "step 1"))

    def check(port, value):
        shifted = value if args.es40 else value << ((port & 3) * 8)
        commands.extend((f"dep R2 {port_io(port):X}", "dep PC 1004", "step 1",
                         f"if R1&FFFFFFFF!={shifted:X} exit 1"))

    def reg(index, value):
        write(0x608, index)
        write(0x609, value)

    check(0x607, 4)
    write(0x604, 0x15)                       # IRQ 9, playback DMA 0
    write(0x608, 12)
    check(0x609, 10)
    # The first DMA byte is at 0x1FF00. At terminal count the 16-bit
    # address wraps within the page; the controller masks the channel.
    samples = [(i * 331 - 12000, 11000 - i * 287) for i in range(64)]
    pcm = b"".join(struct.pack("<hh", *frame) for frame in samples)
    for i, (word,) in enumerate(struct.iter_unpack("<I", pcm)):
        commands.append(f"dep -l {0x1FF00 + i * 4:X} {word:X}")
    for port, value in ((12, 0), (0, 0), (0, 0xFF), (1, 0xFF), (1, 0),
                        (0x87, 1), (11, 0x48), (10, 0)):
        write(port, value)
    reg(0x48, 0x50)                          # 8 kHz, stereo signed 16-bit
    reg(6, 0)
    reg(7, 0)
    reg(14, 0)
    reg(15, 63)
    if args.es40:
        for port, value in ((0x20, 0x11), (0xA0, 0x11), (0x21, 0x20), (0xA1, 0x28),
                            (0x21, 4), (0xA1, 2), (0x21, 1), (0xA1, 1),
                            (0x21, 0xFB), (0xA1, 0xFD)):
            write(port, value)
    else:
        write(0x4D1, 2)                      # PIC2 IRQ9 level-sensitive
    reg(10, 2)
    reg(9, 1)
    commands.extend(("dep -l 1100 C3FFFFFF", "dep PC 1100",
                     "step 5000000"))
    check(8, 1)
    check(8, 0)
    check(0x60A, 1)
    check(0xA0, 2)
    if args.es40:
        check(0x20, 4)
        commands.extend(("dep R2 801F8000000", "dep PC 1004", "step 1",
                         "if R1!=29 exit 1"))
    write(0x60A, 0)
    check(0x60A, 0)
    check(0xA0, 0)
    if args.es40:
        write(0xA0, 0x20)
        write(0x20, 0x20)
        check(0x20, 0)
    write(12, 0)
    check(0, 0)
    check(0, 0)
    # Switch to programmed I/O. The status bits identify the next byte
    # (left/right and low/high) before each write to the playback port.
    reg(9, 0)
    reg(0x49, 0x40)
    reg(9, 0x41)
    probe_pcm = struct.pack("<hh", 12345, -23456)
    for value, phase in zip(probe_pcm, (6, 14, 2, 10)):
        check(0x60A, phase)
        write(0x60B, value)
    commands.extend(("dep PC 1100", "step 100000"))
    reg(9, 0)
    commands.extend(("dep PC 1100", "step 5000000"))
    # Change encoding without changing the DAC clock. Earlier output must
    # survive; each mu-law byte feeds both channels when mono is selected.
    reg(0x48, 0x20)
    reg(9, 0x41)
    for value in (0x80, 0x00):
        check(0x60A, 14)
        write(0x60B, value)
        commands.extend(("dep PC 1100", "step 100000"))
    reg(9, 0)
    commands.extend(("dep PC 1100", "step 5000000"))
    commands.extend(("ex wss frames", "exit 0"))
    with tempfile.TemporaryDirectory() as work:
        script = Path(work) / "wss.ini"
        script.write_text("\n".join(commands) + "\n")
        raw = Path(work) / "playback.raw"
        env = dict(os.environ, SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=str(raw),
                   SDL_DISKAUDIODELAY="1")
        result = subprocess.run([args.sim.resolve(), script], env=env, cwd=work,
                                capture_output=True, timeout=60, text=True)
        if result.returncode or "%SIM-ERROR" in result.stdout or not raw.exists():
            raise RuntimeError(result.stdout[-2000:] + result.stderr[-500:])
        output = raw.read_bytes()
        assert pcm in output, "DMA samples missing from SDL output"
        assert probe_pcm in output, "PIO samples missing from SDL output"
        assert struct.pack("<4h", 32124, 32124, -32124, -32124) in output, "mu-law playback"
    print("PASS ES40 WSS playback" if args.es40 else "PASS Mikasa WSS playback")


if __name__ == "__main__":
    main()
