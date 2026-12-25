#!/usr/bin/env python3
"""
p4upload - install files on the P4-DOS board's disks over the USB serial port, through
the BIOS monitor (no need to move the SD card).

    python p4upload.py COM7 build/KERNEL.ELF C:\\P4DOS\\KERNEL.ELF [local remote ...] [--boot]

Opening the port resets the board; the tool presses Esc during the POST to enter the
monitor, sends every file with the monitor's RECV command (base64, CRC-32 checked) and,
with --boot, starts the system afterwards.
"""
import base64
import os
import re
import sys
import time
import zlib

import serial

ANSI = re.compile(rb'\x1b\[[0-9;?]*[A-Za-z]')


class Board:
    def __init__(self, port):
        self.s = serial.Serial(port, 115200, timeout=0.1)
        # reset the board (USB-Serial-JTAG: RTS pulse with DTR low)
        self.s.dtr = False
        self.s.rts = True
        time.sleep(0.1)
        self.s.rts = False
        self.buf = b''

    def read_until(self, pattern, timeout):
        rx = re.compile(pattern)
        end = time.time() + timeout
        while True:
            m = rx.search(self.buf)
            if m:
                self.buf = self.buf[m.end():]
                return m
            if time.time() > end:
                break
            d = self.s.read(4096)
            if d:
                self.buf += ANSI.sub(b'', d)
        raise TimeoutError('timeout waiting for %r; got: %r' % (pattern, self.buf[-300:]))

    def send(self, data):
        self.s.write(data)
        self.s.flush()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    boot = '--boot' in sys.argv
    if len(args) < 3 or len(args) % 2 == 0:
        sys.exit(__doc__)
    port, pairs = args[0], list(zip(args[1::2], args[2::2]))

    b = Board(port)
    print('waiting for the BIOS POST...')
    b.read_until(rb'ESC for the BIOS monitor', 30)   # the POST's key prompt
    b.send(b'\x1b')
    b.read_until(rb'MON [^>]*> ', 10)
    for local, remote in pairs:
        data = open(local, 'rb').read()
        print('%s -> %s (%d bytes)' % (local, remote, len(data)), end=' ', flush=True)
        b.send(('recv %s %d\r' % (remote, len(data))).encode())
        b.read_until(rb'READY', 10)
        enc = base64.b64encode(data).rstrip(b'=')
        t0 = time.time()
        lines = [enc[j:j + 76] for j in range(0, len(enc), 76)]
        for i in range(0, len(lines), 16):
            group = lines[i:i + 16]
            b.send(b'\r'.join(group) + b'\r')
            # flow control: the BIOS acknowledges every 16 lines, except after the last
            # line (it has all the bytes then and answers OK at once)
            if len(group) == 16 and i + 16 < len(lines):
                b.read_until(rb'#', 10)
        m = b.read_until(rb'(OK [0-9a-f]{8}|ERR [^\r\n]*)', 60 + len(data) / 20000)
        reply = m.group(1).decode()
        want = '%08x' % (zlib.crc32(data) & 0xFFFFFFFF)
        if reply != 'OK ' + want:
            sys.exit('\nfailed: %s (expected CRC %s)' % (reply, want))
        print('OK, %.1f KB/s' % (len(data) / 1024 / max(time.time() - t0, 0.001)))
        b.read_until(rb'MON [^>]*> ', 10)
    if boot:
        b.send(b'boot\r')
        print('booting')
    b.s.close()


if __name__ == '__main__':
    main()
