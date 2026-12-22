"""Verify the ES40 DE500 PCI function, serial ROM, DMA, and interrupts."""
import os
import re
import select
import socket
import struct
import subprocess
import sys
import time
import zlib
from contextlib import contextmanager
from pathlib import Path


def desc(status, ctl, addr1, addr2):
    return struct.pack('<IIII', status, ctl, addr1, addr2)


def payload(mac):
    return mac + bytes.fromhex('02000000000288b5') + b'x' * 46


@contextmanager
def console(binary):
    if sys.platform == 'darwin':
        # macOS libedit suppresses the command prompt on pipes.
        import tty
        master, slave = os.openpty()
        with os.fdopen(master, 'r+b', buffering=0) as stream:
            with os.fdopen(slave, 'r+b', buffering=0) as terminal:
                tty.setraw(slave)
                sim = subprocess.Popen([binary], stdin=terminal, stdout=terminal,
                                       stderr=subprocess.STDOUT)
            try:
                yield stream, stream
            finally:
                # Keep the terminal alive until libedit has read the quit line.
                deadline = time.monotonic() + 10
                while sim.poll() is None:
                    remaining = max(0, deadline - time.monotonic())
                    if not select.select([stream], [], [], remaining)[0] or not stream.read(4096):
                        break
                try:
                    sim.wait(timeout=max(1, deadline - time.monotonic()))
                except subprocess.TimeoutExpired:
                    sim.kill()
                    sim.wait()
                    raise
    else:
        with subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as sim:
            yield sim.stdin, sim.stdout


def run():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reserve:
        peer.bind(('127.0.0.1', 0))
        reserve.bind(('127.0.0.1', 0))
        local = reserve.getsockname()
        reserve.close()
        peer.settimeout(3)
        binary = Path(__file__).resolve().parents[2] / 'BIN/alpha'
        with console(binary) as (writer, reader):
            def prompt():
                response = b''
                deadline = time.monotonic() + 10
                while not response.endswith(b'sim> '):
                    remaining = max(deadline - time.monotonic(), 0)
                    if not select.select([reader], [], [], remaining)[0]:
                        raise RuntimeError(response.decode())
                    chunk = os.read(reader.fileno(), 65536)
                    if not chunk:
                        raise RuntimeError(response.decode())
                    response += chunk
                return response[:-5].decode()

            def cmd(command):
                writer.write((command + '\n').encode())
                writer.flush()
                return prompt()

            def deposit(addr, data):
                for offset in range(0, len(data), 8):
                    word = int.from_bytes(data[offset:offset + 8], 'little')
                    cmd(f'dep {addr + offset:X} {word:X}')

            def examine(location):
                if isinstance(location, int):
                    location = f'{location:X}'
                output = cmd(f'ex {location}')
                match = re.search(r':\s*([A-Fa-f0-9]+)', output)
                assert match, output
                return int(match[1], 16)

            try:
                prompt()
                cmd('set cpu es40')
                cmd('set cpu 256m')
                cmd('reset es40')
                endpoint = f'udp:{local[1]}:127.0.0.1:{peer.getsockname()[1]}'
                attach = cmd(f'attach tulip {endpoint}')
                assert f'attached to {endpoint}' in cmd('show tulip'), attach
                mac = bytes.fromhex('020000000001')
                packet = payload(mac)
                mac_filter = b''.join(mac[i:i + 2] * 2 for i in (0, 2, 4))
                deposit(0x3000, mac_filter * 16)
                deposit(0x4000, packet[:40])
                deposit(0x4100, packet[40:])
                # A setup descriptor followed by one TX descriptor with two buffers.
                deposit(0x2000, desc(1 << 31, (0x20 << 22) | 192, 0x3000, 0))
                deposit(0x2010, desc(1 << 31, (0x388 << 22) | (20 << 11) | 40,
                                     0x4000, 0x4100))
                # RX uses a chain pointer and a second descriptor with two buffers.
                deposit(0x2100, desc(1 << 31, (4 << 22) | 32, 0x5000, 0x2200))
                deposit(0x2200, desc(1 << 31, (8 << 22) | (32 << 11) | 32,
                                     0x5100, 0x5200))
                def io(addr, value=None, quad=False):
                    cmd(f'dep r2 {addr:X}')
                    if value is not None:
                        cmd(f'dep r1 {value:X}')
                    word = (0x6C620000 if value is None else 0x7C220000) | (0x1000 if quad else 0)
                    cmd(f'dep -l 1000 {word:X}')
                    cmd('dep pc 1000')
                    result = cmd('step 1')
                    assert 'Step expired' in result, result
                    return examine('r3') & (0xffffffffffffffff if quad else 0xffffffff)

                config = 0x803FE002000
                bar = 0x80200010000
                requests = 0x801A0000300
                assert examine('palmode') == 1
                assert io(config) == 0xffffffff
                cmd('set es40 de500')
                assert io(config) == 0x00191011
                assert io(config+0x2c) == 0x500b1011
                io(config+0x14,0xffffffff)
                assert io(config+0x14) == 0xffffff80
                io(config+0x14,0x10000)
                io(config+4,6)
                io(0x80380000000,1,quad=True)

                def rom_word(address):
                    io(bar+0x48,0x800)
                    for bit in range(8,-1,-1):
                        val=0x801|((((6<<6)|address)>>bit)&1)*4
                        io(bar+0x48,val)
                        io(bar+0x48,val|2)
                    assert io(bar+0x48)&8==0
                    word=0
                    for _ in range(16):
                        io(bar+0x48,0x801)
                        io(bar+0x48,0x803)
                        word=(word<<1)|bool(io(bar+0x48)&8)
                    io(bar+0x48,0x800)
                    return word

                rom = b''.join(rom_word(i).to_bytes(2, 'little') for i in range(64))
                assert int.from_bytes(rom[126:], 'little') == (zlib.crc32(rom[:126]) & 0xffff)
                assert rom[18:20] == bytes([3, 1])     # extended media, one controller
                assert rom[20:26] == bytes.fromhex('08002b000002')
                assert rom[26] == 4                    # PCI slot
                leaf = int.from_bytes(rom[27:29], 'little')
                assert leaf == 30
                assert rom[leaf:leaf + 3] == bytes([0, 1, 4])  # NWay, four media blocks
                offset = leaf + 3
                for length, block, medium in ((6, 2, 0), (6, 2, 4), (8, 4, 3), (8, 4, 5)):
                    assert rom[offset:offset + 3] == bytes([0x80 | length, block, medium])
                    offset += 1 + length
                # The 21143 SYM selection sequence leaves the 10 Mb/s SIA in reset.
                io(bar+0x30, 0)
                io(bar+0x68, 0)
                io(bar+0x70, 0)
                assert io(bar+0x60) & 6 == 6
                for mode in (0x01840000, 0x01840200):
                    io(bar+0x30, mode)                # PS, PCS, SCR and optional FD
                    assert io(bar+0x60) & 0x7006 == 4
                    io(bar+0x30, 0)
                    assert io(bar+0x60) & 6 == 6
                io(bar+0x68, 1)
                io(bar+0x30, 0x40000)                # forced SYM, 100BASE-TX
                assert io(bar+0x60) & 6 == 4
                io(bar+0x30, 0)
                io(bar+0x70, 0x300C0)                # NWay, 10 HD and both 100 modes
                io(bar+0x60, 0x1000)
                assert io(bar+0x60) & 0x7000 == 0x1000
                cmd('dep -l 1100 C3FFFFFF')
                for _ in range(32):
                    cmd('dep pc 1100')
                    cmd('step 500000')
                    if io(bar+0x60) & 0x7000 == 0x5000:
                        break
                assert io(bar+0x60) == 0x01E1D004
                assert io(bar+0x28) & 0x10
                io(bar+0x28, 0x1ffff)
                io(bar+0x20,0x2000)
                io(bar+0x18,0x2100)
                io(bar+0x38,0x10041)
                io(bar+0x30,0x42202)                 # 100BASE-TX full duplex, TX and RX
                # SIMH probes the backend for reflected DEC loopback frames.
                for _ in range(16):
                    received, address = peer.recvfrom(1024)
                    if received == packet:
                        break
                    assert received[12:14] == bytes.fromhex("9000"), received.hex()
                else:
                    raise AssertionError("Guest frame did not reach UDP peer")
                assert examine(0x2000) & 0xffffffff == 0x7fffffff
                assert examine(0x2010) & 0xffffffff == 0
                assert io(requests,quad=True)&(1<<36)
                io(bar+0x28,0x1ffff)
                assert io(requests,quad=True)&(1<<36)==0
                peer.sendto(payload(bytes.fromhex('020000000009')),address)
                peer.sendto(packet,address)
                cmd('dep -l 1100 C3FFFFFF')
                for _ in range(12):
                    cmd('dep pc 1100')
                    cmd('step 500000')
                    if examine(0x2200)&(1<<31)==0:
                        break
                assert examine(0x2100)&0xffffffff==0x200
                assert examine(0x2200)&0xffffffff==(64<<16)|0x100
                raw = b''.join(examine(addr).to_bytes(8, 'little')
                               for addr in (*range(0x5000, 0x5020, 8), *range(0x5100, 0x5120, 8)))
                assert raw == packet + struct.pack('<I', zlib.crc32(packet)), raw.hex()
                assert io(requests,quad=True)&(1<<36)
                io(bar+0x28,0x1ffff)
                assert io(requests,quad=True)&(1<<36)==0
                cmd('detach tulip')
                assert io(bar+0x60) & 0x7006 == 6
                assert io(bar+0x28) & 0x1000
                cmd('set es40 node500')
                assert io(config) == 0xffffffff
            finally:
                writer.write(b'quit\n')
                writer.flush()
    print('PASS ES40 DE500 serial ROM, 100BASE-TX, NWay, DMA and interrupts')


if __name__ == '__main__':
    run()
