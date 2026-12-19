"""Verify the Mikasa Tulip PROM, descriptor DMA, filtering, and interrupts."""
import os
import re
import select
import socket
import struct
import subprocess
import time
import zlib
from pathlib import Path


def mem(op, ra, rb, disp=0):
    return (op << 26) | (ra << 21) | (rb << 16) | (disp & 0xffff)


def desc(status, ctl, addr1, addr2):
    return struct.pack('<IIII', status, ctl, addr1, addr2)


def payload(mac):
    return mac + bytes.fromhex('02000000000288b5') + b'x' * 46


def run():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reserve:
        peer.bind(('127.0.0.1', 0))
        reserve.bind(('127.0.0.1', 0))
        local = reserve.getsockname()
        reserve.close()
        peer.settimeout(3)
        binary = Path(__file__).resolve().parents[2] / 'BIN/alpha'
        with subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as sim:
            def prompt():
                response = b''
                deadline = time.monotonic() + 10
                while not response.endswith(b'sim> '):
                    remaining = max(deadline - time.monotonic(), 0)
                    if not select.select([sim.stdout], [], [], remaining)[0]:
                        raise RuntimeError(response.decode())
                    chunk = os.read(sim.stdout.fileno(), 65536)
                    if not chunk:
                        raise RuntimeError(response.decode())
                    response += chunk
                return response[:-5].decode()

            def cmd(command):
                sim.stdin.write((command + '\n').encode())
                sim.stdin.flush()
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
                cmd('set cpu alphaserver1000-4/266')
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
                registers = {
                    0: 0x1e00b0298, 1: 0x10000, 2: 0x300010000,
                    3: 0x2000, 4: 0x2100, 5: 0x10041, 6: 0x2002, 8: 0x18145, 9: 0x2000,
                }
                for register, value in registers.items():
                    cmd(f'dep r{register} {value:X}')
                program = [
                    mem(0x2c, 1, 0),       # config memory BAR
                    mem(0x2c, 3, 2, 0x20), # transmit list
                    mem(0x2c, 4, 2, 0x18), # receive list
                    mem(0x2c, 5, 2, 0x38), # interrupt mask
                    mem(0x2c, 6, 2, 0x30), # start TX and RX
                    mem(0x28, 7, 2, 0x28), # read status
                    0xc3ffffff,            # BR R31 to self
                    0,
                ]
                deposit(0x1000, struct.pack('<8I', *program))
                # Read the PCI class/revision dword relative to the BAR1 config address.
                deposit(0xff8, struct.pack('<I', mem(0x28, 7, 0, (0x08 - 0x14) << 5)))
                cmd('dep pc FF8')
                cmd('step 1')
                assert examine('r7') == 0x02000023  # Ethernet, DC21040 pass 2.3
                cmd('dep pc 1000')
                cmd('step 6')
                assert examine('r7') & 0x10001 == 0x10001
                assert examine('mikasa irqsmm') & 0x1
                # A DC21040 driver resets the CSR9 byte pointer before reading
                # the DEC station address PROM and its synchronization pattern.
                prom_reader = (mem(0x2c, 31, 2, 0x48), mem(0x28, 7, 2, 0x48),
                               0xc3fffffe)  # BR back to the read
                deposit(0x1100, struct.pack('<3I', *prom_reader))
                cmd('dep pc 1100')
                cmd('step 1')
                prom = bytearray()
                for _ in range(32):
                    cmd('step 2')
                    prom.append(examine('r7') & 0xff)
                assert prom[:6] == bytes.fromhex('08002b000001'), prom.hex()
                assert prom[:8] == prom[8:16][::-1] == prom[16:24], prom.hex()
                assert prom[24:] == bytes.fromhex('ff0055aaff0055aa'), prom.hex()
                # The host backend sends DEC loopback frames to count reflections.
                while True:
                    data, source = peer.recvfrom(4096)
                    if data == packet:
                        break
                    assert data[12:14] == bytes.fromhex("9000"), data.hex()
                assert examine(0x2000) & 0xffffffff == 0x7fffffff
                assert examine(0x2010) & 0xffffffff == 0
                rx_control = (mem(0x2c, 9, 2, 0x30), mem(0x28, 7, 2, 0x28),
                              mem(0x2c, 6, 2, 0x30), 0xc3ffffff)
                deposit(0x1040, struct.pack('<4I', *rx_control))
                cmd('dep pc 1040')
                cmd('step 2')
                assert examine('r7') & 0xe0140 == 0x100  # RX stopped, no RX IRQ
                peer.sendto(packet, source)
                cmd('dep pc 1018')
                time.sleep(0.05)
                cmd('step 400000')
                assert examine(0x2100) & 0x80000000  # RX disabled
                cmd('dep pc 1048')
                cmd('step 400000')
                assert examine(0x2100) & 0x80000000  # RX enabled, no stale packet
                peer.sendto(payload(bytes.fromhex('020000000009')), source)
                peer.sendto(packet, source)
                for _ in range(8):
                    cmd('step 200000')
                    if examine(0x2200) & 0x80000000 == 0:
                        break
                assert examine(0x2100) & 0xffffffff == 0x200
                assert examine(0x2200) & 0xffffffff == (64 << 16) | 0x100
                raw = b''.join(examine(addr).to_bytes(8, 'little')
                               for addr in (*range(0x5000, 0x5020, 8), *range(0x5100, 0x5120, 8)))
                assert raw == packet + struct.pack('<I', zlib.crc32(packet)), raw.hex()
                status_program = (mem(0x28, 7, 2, 0x28), mem(0x2c, 8, 2, 0x28),
                                  mem(0x28, 7, 2, 0x28), 0xc3ffffff)
                deposit(0x1020, struct.pack('<4I', *status_program))
                cmd('dep pc 1020')
                cmd('step 1')
                assert examine('r7') & 0x10040 == 0x10040
                cmd('step 2')
                assert examine('r7') & 0x10045 == 0
                assert examine('mikasa irqsmm') & 0x1 == 0
                # Stop TX at IPL 20. Both CSR7 enables are required to assert
                # INTA, even when the stop event is visible in CSR5.
                cmd('dep mikasa paldapb 1')
                cmd('dep -l 11F0 A')  # SWPPAL with a VMS PCB
                cmd('dep r16 0')
                cmd('dep r17 1200')
                cmd('dep r18 6000')
                cmd('dep pc 11F0')
                cmd('step 1')
                assert examine('paltype') == 1
                cmd('dep dmapen 0')
                cmd('dep mikasa palscbb 0')
                cmd('dep mikasa irqmask 1')
                deposit(0x900, struct.pack('<Q', 0x1800))
                deposit(0x1800, struct.pack('<I', 0xc3ffffff))
                cmd('dep r30 8000')
                cmd('dep r16 14')
                cmd('dep r10 2')     # TX stopped only
                cmd('dep r11 8002')  # abnormal summary and TX stopped
                irq_program = (0x0f, mem(0x2c, 31, 2, 0x30),
                               mem(0x2c, 10, 2, 0x38), mem(0x28, 7, 2, 0x28),
                               mem(0x2c, 11, 2, 0x38), 0x0f, 0xc3ffffff)
                deposit(0x1200, struct.pack('<7I', *irq_program))
                cmd('dep pc 1200')
                cmd('step 4')
                assert examine('pc') == 0x1210
                assert examine('r7') & 0x8002 == 0x8002
                assert examine('mikasa irqsmm') & 1 == 0
                cmd('step 1')
                assert examine('mikasa irqsmm') & 1
                # Lower IPL to deliver the level-triggered VMS SCB interrupt.
                cmd('dep r16 7')
                cmd('step 6')
                assert examine('pc') == 0x1800
                assert examine('mikasa palipl') == 20
                assert examine('r30') == 0x7fc0  # one interrupt frame
            finally:
                sim.stdin.write(b'quit\n')
                sim.stdin.flush()
                assert sim.wait(timeout=3) == 0

        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as released:
            released.bind(local)
        print('PASS Tulip PROM, TX/RX DMA over UDP, filter, FCS, RX stop/start, and VMS PCI interrupt')


if __name__ == '__main__':
    run()
