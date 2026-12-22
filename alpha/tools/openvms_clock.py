#!/usr/bin/env python3
"""Measure OpenVMS time against the host monotonic clock on a POSIX PTY.

Run python3 alpha/tools/openvms_clock.py BIN/alpha example.ini and boot normally.
At an idle DCL prompt press Ctrl-] to sample. Use a fresh CSV for each run.
Compare SET CPU NOJIT plus CACHE=DISABLE, NOJIT plus CACHE=ENABLE, and JIT.
Keep the CPU model, idle setting and guest workload unchanged.
"""
import argparse
import csv
from datetime import datetime
import os
from pathlib import Path
import pty
import re
import select
import time

MONTHS = "JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC".split()
STAMP = re.compile(rb"SIMH-CLOCK +(\d{1,2})-([A-Z]{3})-(\d{4}) +(\d+):(\d+):(\d+)\.(\d{2})", re.I)


def sample(fd, display):
    """Time only the interval from submitting the line to receiving its result."""
    def receive(deadline):
        delay = deadline - time.monotonic()
        if delay <= 0 or not select.select([fd], [], [], delay)[0]:
            raise TimeoutError("No console response. Check the DCL prompt.")
        data = os.read(fd, 4096)
        if not data:
            raise EOFError("Console closed")
        if display:
            os.write(1, data)
        return data

    # Echo pacing avoids overrunning the serial port. Never resend a character.
    for ch in b'WRITE SYS$OUTPUT "SIMH-CLOCK ",F$TIME()':
        os.write(fd, bytes([ch]))
        deadline = time.monotonic() + 5
        while ch not in receive(deadline):
            pass
    start = time.monotonic()
    os.write(fd, b'\r')
    buf = b""
    while True:
        buf = (buf + receive(start + 15))[-4096:]
        match = STAMP.search(buf.replace(b"\0", b""))
        if match:
            end = time.monotonic()
            day, month, year, hour, minute, second, cs = match.groups()
            stamp = datetime(int(year), MONTHS.index(month.decode().upper()) + 1,
                             int(day), int(hour), int(minute), int(second), int(cs) * 10000)
            return (start + end) / 2, stamp, end - start


def measure(fd, seconds, interval, path, display=False):
    if interval <= 0 or seconds < interval:
        raise ValueError("Require duration >= interval > 0")
    with open(path, "x", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["host_s", "guest_time", "guest_s", "drift_s", "round_trip_s"])
        first = None
        peak = 0.0
        for offset in range(0, seconds + interval, interval):
            if first:
                time.sleep(max(0, first[0] + min(offset, seconds) - time.monotonic()))
            now, stamp, delay = sample(fd, display)
            if first is None:
                first = now, stamp, delay
            host = now - first[0]
            guest = (stamp - first[1]).total_seconds()
            peak = max(peak, abs(guest - host))
            writer.writerow([f"{host:.6f}", stamp.isoformat(), f"{guest:.2f}",
                             f"{guest-host:.6f}", f"{delay:.6f}"])
            stream.flush()
    # Endpoint timing uncertainty plus the centisecond resolution of F$TIME.
    bound = (first[2] + delay) / 2 + 0.01
    print(f"Host {host:.3f}s, guest {guest:.2f}s, drift {guest-host:+.3f}s "
          f"(+/- {bound:.3f}s), rate {guest/host:.6f}x, "
          f"peak absolute drift {peak:.3f}s", flush=True)


def set_mode(fd, mode, display):
    """Stop only between samples and verify the effective simulator settings."""
    def prompt():
        data = b""
        deadline = time.monotonic() + 15
        while not data.endswith(b"sim> "):
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([fd], [], [], left)[0]:
                raise TimeoutError("SIMH did not reach its prompt")
            part = os.read(fd, 4096)
            if not part:
                raise EOFError("Console closed")
            if display:
                os.write(1, part)
            data = (data + part)[-8192:]
        return data

    def command(text):
        os.write(fd, text + b"\r")
        return prompt()

    def current():
        cache = re.search(rb"cache=(enable|disable)", command(b"show cpu cache"))
        jit = re.search(rb"\b(NOJIT|JIT:)", command(b"show cpu jit"))
        if not cache or not jit:
            raise ValueError("Cannot read CPU mode")
        if jit[1] == b"JIT:":
            return "jit"
        return "cache" if cache[1] == b"enable" else "plain"

    os.write(fd, b"\x05")
    prompt()
    try:
        if mode is None:
            return current()
        command(b"set cpu nojit")
        command(b"set cpu cache=disable" if mode == "plain" else b"set cpu cache=enable")
        if mode == "jit":
            command(b"set cpu jit")
        if current() != mode:
            raise ValueError(f"Could not select {mode}")
    finally:
        os.write(fd, b"continue\r")


def matrix(fd, seconds, interval, path, display=False):
    base = Path(path)
    files = {mode: base.with_name(f"{base.stem}-{mode}.csv")
             for mode in ("plain", "cache", "jit")}
    for output in files.values():
        if output.exists():
            raise FileExistsError(output)
    original = set_mode(fd, None, display)
    try:
        for mode, output in files.items():
            time.sleep(1)
            set_mode(fd, mode, display)
            time.sleep(5)
            print(f"Testing {mode} -> {output}", flush=True)
            measure(fd, seconds, interval, output, display)
    finally:
        set_mode(fd, original, display)
        # Let CONTINUE return control to the guest before accepting input.
        time.sleep(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--interval", type=int, default=10)
    parser.add_argument("--matrix", action="store_true",
                        help="Measure plain, cache and JIT modes, then restore the CPU mode")
    parser.add_argument("--csv", default="clock.csv")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.interval <= 0 or args.seconds < args.interval:
        parser.error("Require duration >= interval > 0")
    if not args.command:
        parser.error("Provide the simulator command")
    master = None

    def output(fd):
        nonlocal master
        master = fd
        return os.read(fd, 4096)

    def keyboard(fd):
        data = os.read(fd, 1024)
        if data == b'\x1d' and master is not None:
            try:
                run = matrix if args.matrix else measure
                run(master, args.seconds, args.interval, args.csv, True)
            except (ValueError, OSError, EOFError) as error:
                print(f"Clock test stopped: {error}", flush=True)
            return b'\r'
        return data

    return os.waitstatus_to_exitcode(pty.spawn(args.command, output, keyboard))


if __name__ == "__main__":
    raise SystemExit(main())
