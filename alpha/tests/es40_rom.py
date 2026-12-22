"""Test ES40 SRM loading with synthetic LFU and decompressed images."""

import struct
import subprocess
import tempfile
import zlib
from pathlib import Path


def lfu(data, start=0x8000):
    stream = zlib.compressobj(wbits=-15)
    packed = stream.compress(data) + stream.flush()
    length = 0x2400 + 20 + len(packed)
    image = bytearray((0x240 + length + 4 + 511) & ~511)
    image[4:12] = b'LFU APU\0'
    image[0x218:0x224] = b'CLIPPER\0ALPH'
    struct.pack_into('<I4s', image, 0x22C, length, b'SRM\0')
    struct.pack_into('<I', image, 0x23C, 0x11223344)
    struct.pack_into('<Q', image, 0x250, 0x600000)
    struct.pack_into('<4sI8xI', image, 0x2640, b'WimC', len(packed), start)
    image[0x2654:0x2654 + len(packed)] = packed
    return image


def run():
    binary = Path(__file__).resolve().parents[2] / 'BIN/alpha'
    word = bytes.fromhex('1122334455667788')
    raw = struct.pack('<QQ', 0x8001, 0x600000) + bytes(0x8000) + word
    raw = raw.ljust(0x200010, b'\0')
    update = lfu(word)
    wrong = update.copy()
    wrong[0x218] = ord('X')
    damaged = update.copy()
    damaged[0x2654] = 0xFF
    oversized = update.copy()
    struct.pack_into('<I', oversized, 0x2644, 0xFFFFFFFF)
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / 'erased').write_bytes(b'\xff' * 0x200000)
        for name, image, valid in [
                ('raw', raw, True), ('lfu', update, True), ('flash', raw, True),
                ('platform', wrong, False), ('truncated', update[:-1], False),
                ('corrupt', damaged, False), ('length', oversized, False),
                ('address', lfu(word, 0x200000), False),
                ('overflow', lfu(word, 0x1FFFFC), False)]:
            (Path(tmp) / 'firmware').write_bytes(image)
            commands = ('set cpu es40\nset cpu 256m\nset es40 rom=firmware\n'
                        'dep 8000 1234\nbreak 8000\nset runlimit 10 instructions\n'
                        'boot cpu\nex 8000\n')
            if name == 'flash':
                commands = 'set es40 flash=erased\n' + commands
            if valid:
                # Read both cache sizes, CPU sync, SROM and TIG via PAL LDQ.
                commands += ('dep r12 801100D0000\ndep r13 80110003680\n'
                             'dep r14 80110000780\ndep -l 1000 6D6C1000\n'
                             'dep -l 1004 6DEC1040\ndep -l 1008 6E0D1000\n'
                             'dep -l 100C 6E2E1000\ndep -l 1010 6E4E1040\n'
                             'dep pc 1000\nstep 5\nex r11,r15,r16,r17,r18\n')
            commands += 'quit\n'
            result = subprocess.run([binary], cwd=tmp, input=commands, text=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    timeout=15, check=True)
            output = result.stdout
            if valid:
                assert 'Breakpoint, PC: 8000' in output, (name, output)
                assert '8000:\t8877665544332211' in output, (name, output)
                expected = (4, 0, 0, 0x80, 4) if name == 'flash' else (4, 8, 0xAA, 0x80, 4)
                for reg, value in zip((11, 15, 16, 17, 18), expected):
                    assert f'R{reg}:\t{value:016X}' in output, (name, output)
            else:
                assert 'invalid SRM image' in output, (name, output)
                assert '8000:\t0000000000001234' in output, (name, output)
    print('ES40 SRM image checks passed')


if __name__ == '__main__':
    run()
