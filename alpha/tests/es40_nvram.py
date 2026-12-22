"""Exercise the Clipper SRM sector and RMC EEPROMs across simulator runs."""
from pathlib import Path
import subprocess
import tempfile


SIM = Path(__file__).resolve().parents[2] / 'BIN/alpha'
ENV = 0xF0000
FLASH = 0x80100000000
DPR = 0x80110000000
UNLOCK = [(0x5555, 0xAA), (0x2AAA, 0x55)]
ERASE = UNLOCK + [(0x5555, 0x80)] + UNLOCK + [(ENV, 0x30)]


def program(data, address=ENV):
    return UNLOCK + [(0x5555, 0xA0), (address, data)]


def run(directory, operations, setup='set es40 nvram=board.nvr'):
    lines = ['set on', 'on error exit 1', 'on step ignore', 'set cpu es40',
             setup, 'reset es40', 'dep cpu palmode 1',
             'dep -l 1000 7DAC1000', 'dep -l 1004 6D6C1000']
    for op in operations:
        if isinstance(op, str):
            lines.append(op)
            continue
        index, data = op[:2]
        base = DPR if len(op) > 2 and 'dpr' in op else FLASH
        lines.append(f'dep r12 {base + index * 64:X}')
        if 'read' in op:
            lines += ['dep pc 1004', 'step 1', f'if R11!={data:X} exit 1']
        else:
            lines += [f'dep r13 {data:X}', 'dep pc 1000', 'step 1']
    lines += ['echo PASS', 'exit 0']
    (directory / 'test.ini').write_text('\n'.join(lines) + '\n')
    result = subprocess.run([SIM, 'test.ini'], cwd=directory, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    assert result.returncode == 0 and 'PASS' in result.stdout.splitlines(), result.stdout


def main():
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        # RMC EEPROM byte write, qualifier 29FE. Do not retain mailbox state.
        fru = [(0x3500, 0x33, 'dpr'), (0x35FE, 0x5A, 'dpr'), (0xF9, 0, 'dpr'), (0xFA, 0xFE, 'dpr'),
               (0xFB, 0x29, 'dpr'), (0xFE, 1, 'dpr'), (0xFF, 7, 'dpr'),
               (0xFC, 0, 'read', 'dpr'), (0xFD, 7, 'read', 'dpr')]
        run(root, [(ENV, 0xFF, 'read')] + program(0xF0) + [(ENV, 0xF0, 'read')]
            + program(0x5F) + program(0, ENV - 1) + [(ENV - 1, 0xFF, 'read')] + fru)
        run(root, [(ENV, 0x50, 'read'), (0x29FE, 0x5A, 'read', 'dpr'),
                   (0xFD, 0, 'read', 'dpr')] + ERASE)
        run(root, [(ENV, 0xFF, 'read'), (0x29FE, 0x5A, 'read', 'dpr')])
        run(root, ['set es40 nonvram'] + program(0x12) + [(ENV, 0x12, 'read')])
        run(root, [(ENV, 0xFF, 'read')])
        # A failed load must leave the previous board and the input intact.
        bad = root / 'bad.nvr'
        for image in (b'', (root / 'board.nvr').read_bytes()[:-1], bytes(81928)):
            bad.write_bytes(image)
            run(root, ['set noon', 'set es40 nvram=bad.nvr', 'set on',
                       (0x29FE, 0x5A, 'read', 'dpr')])
            assert bad.read_bytes() == image
        raw = root / 'raw.bin'
        raw.write_bytes(bytes([0xA5]) * 0x200000)
        run(root, ERASE + program(0) + [(ENV, 0xA5, 'read')], 'set es40 flash=raw.bin')
        assert raw.read_bytes() == bytes([0xA5]) * 0x200000
        # A separate writable flash starts erased. Program across a sector
        # boundary and verify protection status and persistence after reload.
        setup = 'set es40 flashrw=update.bin'
        select = UNLOCK + [(0x5555, 0x90)]
        reset = [(0, 0xF0)]
        last = 0x1FFFFF
        run(root, select + [(0x100002, 0, 'read')] + reset
            + program(0xF0, last) + program(0x5F, last)
            + program(0x34, 0x1EFFFF) + program(0x42), setup)
        run(root, [(last, 0x50, 'read'), (ENV, 0x42, 'read')]
            + ERASE[:-1] + [(0x1F0100, 0x30)], setup)
        run(root, [(last, 0xFF, 'read'), (0x1EFFFF, 0x34, 'read'),
                   (ENV, 0x42, 'read')] + select + [(2, 1, 'read')] + reset
            + ERASE + program(0, last), 'set es40 flash=update.bin')
        run(root, ['set noon', 'set es40 flashrw=bad.nvr', 'set on',
                   (ENV, 0x42, 'read'), (last, 0xFF, 'read')]
            + ERASE[:-1] + [(0x5555, 0x10)], setup)
        assert bad.read_bytes() == bytes(81928)
        assert (root / 'update.bin').read_bytes() == b'\xff' * 0x200000
    print('PASS ES40 environment flash and RMC EEPROM persistence')


if __name__ == '__main__':
    main()
