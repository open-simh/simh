"""Exercise a Mikasa RRD42 and an RZ58 on the same NCR bus."""
import subprocess
import sys
import tempfile
from pathlib import Path


def scsi(target, cdb, count=0, status=0, write=False):
    """Run one NCR script and verify its completion and SCSI status."""
    cdb = bytes.fromhex(cdb)
    ops = [(0x40000000 | target << 16, 0), (0x0A000000 | len(cdb), 0x4000)]
    if not count and status:
        # Expect CHECK CONDITION before the target asks for a data transfer.
        # Jump to the STATUS MOVE, or interrupt with an unexpected phase.
        ops += [(0x830B0000, 0x2020), (0x98080000, 0xDEAD)]
    if count:
        ops.append(((0x08000000 if write else 0x09000000) | count, 0x6000))
    ops += [(0x0B000001, 0x8000), (0x0F000001, 0x8001),
            (0x48000000, 0), (0x98080000, 0x1234)]
    commands = []
    for i, (op, arg) in enumerate(ops):
        commands.append(f'dep {0x2000 + i * 8:X} {arg:08X}{op:08X}')
    for i in range(0, len(cdb), 8):
        word = int.from_bytes(cdb[i:i+8], 'little')
        commands.append(f'dep {0x4000 + i:X} {word:X}')
    commands += ['dep 8000 FFFF', 'dep PC 1008', 'step 2']
    if cdb[0] in (0x28, 0x2A):
        commands += ['dep PC 1100', 'step 10000']
    commands += ['dep PC 1010', 'step 1']
    if write and status:
        # DATA OUT was rejected. Check the residual and restart at STATUS.
        commands += ['dep PC 1014', 'step 1', f'if R7&FFFFFF!={count:X} exit 1',
                     'dep R4 2018', 'dep PC 100C', 'step 2', 'dep R4 2000']
    commands += ['if R6!=1234 exit 1', f'if 8000!={status:X} exit 1']
    return '\n'.join(commands)


def run(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        medium = root / 'cd.iso'
        data = bytes(512) + bytes.fromhex('0123456789abcdef') + bytes(1528)
        medium.write_bytes(data)
        disk = root / 'disk.img'
        disk.write_bytes(bytes(2048))
        commands = f"""set verify
set on
on error exit 1
on step ignore
set cpu alphaserver1000-4/266
set dka100 rrd42
attach dka100 "{medium}"
attach -e dka0 "{disk}"
reset
show dka100 type
show dka0 type
dep R0 1E0060298
dep R1 10000
dep R2 300010000
dep R3 3000
dep R4 2000
dep -l 1000 B0200000
dep -l 1004 B0620010
dep -l 1008 B3E20034
dep -l 100C B082002C
dep -l 1010 A0C20030
dep -l 1014 A0E20024
dep -m 1100 BR R31,1100
dep PC 1000
step 2
{scsi(0, '12 00 00 00 24 00', 36)}
if 6000&FFFF!=0 exit 1
if 6010&FFFFFFFF!=38355A52 exit 1
{scsi(1, '12 00 00 00 24 00', 36)}
if 6000&FFFF!=8005 exit 1
if 6010&FFFFFFFFFF!=3234445252 exit 1
{scsi(1, '25 00 00 00 00 00 00 00 00 00', 8)}
if 6000!=0002000003000000 exit 1
{scsi(1, '28 00 00 00 00 01 00 00 01 00', 512)}
if 6000!=EFCDAB8967452301 exit 1
{scsi(1, '1A 00 01 00 14 00', 20)}
if 6000&FFFFFFFF!=08800113 exit 1
if 6008!=0026060100020000 exit 1
{scsi(1, '5A 00 41 00 00 00 00 00 18 00', 24)}
if 6000!=0800000080011600 exit 1
if 6010!=0601 exit 1
{scsi(1, '1A 00 0D 00 14 00', 20)}
if 6000&FFFFFFFF!=08800113 exit 1
if 6008!=0000060D00020000 exit 1
{scsi(1, '43 00 00 00 00 00 00 00 14 00', 20)}
if 6000!=0001140001011200 exit 1
if 6008!=00AA140000000000 exit 1
if 6010&FFFFFFFF!=04000000 exit 1
{scsi(1, '43 00 00 00 00 00 00 00 0C 40', 12)}
if 6000!=0001140001010A00 exit 1
if 6008&FFFFFFFF!=0 exit 1
{scsi(1, '43 02 01 00 00 00 00 00 0C 00', 12)}
if 6000!=0001140001010A00 exit 1
if 6008&FFFFFFFF!=00020000 exit 1
dep 6000 FFFFFFFFFFFFFFFF
{scsi(1, '2A 00 00 00 00 01 00 00 01 00', 512, status=2, write=True)}
{scsi(1, '03 00 00 00 12 00', 18)}
if 6000&FF0000!=070000 exit 1
if 6008&FF00000000!=2700000000 exit 1
dep 6000 DEADBEEF12345678
{scsi(0, '2A 00 00 00 00 01 00 00 01 00', 512, write=True)}
detach dka0
detach dka100
{scsi(1, '12 00 00 00 24 00', 36)}
if 6000&FFFF!=8005 exit 1
{scsi(1, '00 00 00 00 00 00', status=2)}
{scsi(1, '03 00 00 00 12 00', 18)}
if 6000&FF0000!=020000 exit 1
if 6008&FF00000000!=3A00000000 exit 1
dep 6000 DEADBEEF12345678
{scsi(1, '25 00 00 00 00 00 00 00 00 00', status=2)}
if 6000!=DEADBEEF12345678 exit 1
{scsi(1, '03 00 00 00 12 00', 18)}
if 6000&FF0000!=020000 exit 1
if 6008&FF00000000!=3A00000000 exit 1
set dka100 rz58
attach -r dka100 "{medium}"
{scsi(1, '12 00 00 00 24 00', 36)}
if 6000&FFFF!=0 exit 1

; Closing a second SRM open of DKA0 must leave the first channel usable.
detach dka100
set dka0 rrd42
attach -r dka0 "{medium}"
reset
dep mikasa PALDAPB 1
dep tlb IMINI[0] 10001
dep tlb IMINI[2] 1
dep tlb IMINI[3] FFFF
dep cpu PALMODE 0
dep -l 3000 BF
dep 4000 30414B44
dep R16 10
dep R17 4000
dep R18 4
dep PC 20003000
step 1
if R0!=1 exit 1
dep PC 20003000
step 1
if R0!=2 exit 1
dep R16 11
dep R17 2
dep PC 20003000
step 1
if R0!=0 exit 1
dep R16 13
dep R18 200
dep R19 6000
dep R20 1
dep 6000 0
dep PC 20003000
step 1
if R0!=8000000000000000 exit 1
dep R17 1
dep PC 20003000
step 1
if R0!=200 exit 1
if 6000!=EFCDAB8967452301 exit 1
exit 0
"""
        script = root / 'test.ini'
        script.write_text(commands)
        result = subprocess.run([binary, script], cwd=root, text=True, timeout=30,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        assert result.returncode == 0, result.stdout
        assert 'type=RRD42' in result.stdout and 'type=RZ58' in result.stdout
        assert medium.read_bytes() == data
        assert disk.read_bytes()[512:520] == bytes.fromhex('78563412efbeadde')


if __name__ == '__main__':
    binary = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else (
        Path(__file__).resolve().parents[2] / 'BIN/alpha')
    run(binary)
    print('PASS Mikasa RRD42 and RZ58')
