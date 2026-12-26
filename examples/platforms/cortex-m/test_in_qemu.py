#!/usr/bin/env python3
"""Runs the firmware on an emulated LM3S6965 (QEMU) and talks Modbus RTU to it over its UART.

Usage: test_in_qemu.py firmware.elf

The requests are the ones of examples/core/example_bare_metal.cpp, which plays them against a simulation of the board;
here the same code answers them from a Cortex-M3, with the real interrupts, vector table and linker script.
"""

import os
import select
import subprocess
import sys
import time


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return bytes([crc & 0xFF, crc >> 8])


def frame(unit, pdu):
    body = bytes([unit]) + bytes(pdu)
    return body + crc16(body)


class Board:
    def __init__(self, firmware):
        self.qemu = subprocess.Popen(
            ["qemu-system-arm", "-M", "lm3s6965evb", "-nographic", "-monitor", "none", "-serial", "stdio",
             "-kernel", firmware],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
        self.out = self.qemu.stdout.fileno()

    def exchange(self, request, wait):
        """Sends a frame and returns what arrives until the line has been quiet for 50 ms, or nothing within `wait`."""
        self.qemu.stdin.write(request)
        reply = b""
        deadline = time.monotonic() + wait
        while True:
            timeout = 0.05 if reply else max(0.0, deadline - time.monotonic())
            readable, _, _ = select.select([self.out], [], [], timeout)
            if not readable:
                return reply
            piece = os.read(self.out, 512)
            if not piece:
                raise RuntimeError("QEMU ended: " + self.qemu.stderr.read().decode(errors="replace"))
            reply += piece

    def close(self):
        self.qemu.kill()
        self.qemu.wait()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    board = Board(sys.argv[1])
    failures = 0

    def check(what, request, expected, wait=5.0):
        nonlocal failures
        reply = board.exchange(request, wait)
        ok = reply == expected
        failures += 0 if ok else 1
        print("%-4s %-46s -> %s" % ("ok" if ok else "FAIL", what, reply.hex(" ") or "(no reply)"))
        if not ok:
            print("     expected %s" % (expected.hex(" ") or "(no reply)"))

    try:
        read_four = frame(1, [0x03, 0x00, 0x00, 0x00, 0x04])
        check("read registers 0-3", read_four, frame(1, [0x03, 0x08] + [0] * 8))
        check("write register 2 = 0x1234", frame(1, [0x06, 0x00, 0x02, 0x12, 0x34]),
              frame(1, [0x06, 0x00, 0x02, 0x12, 0x34]))
        check("read registers 0-3", read_four, frame(1, [0x03, 0x08, 0, 0, 0, 0, 0x12, 0x34, 0, 0]))
        check("write registers 0-1", frame(1, [0x10, 0x00, 0x00, 0x00, 0x02, 0x04, 0xAB, 0xCD, 0x00, 0x07]),
              frame(1, [0x10, 0x00, 0x00, 0x00, 0x02]))
        check("read registers 0-3", read_four, frame(1, [0x03, 0x08, 0xAB, 0xCD, 0, 7, 0x12, 0x34, 0, 0]))
        check("switch the LED on", frame(1, [0x05, 0x00, 0x00, 0xFF, 0x00]), frame(1, [0x05, 0x00, 0x00, 0xFF, 0x00]))
        check("read the LED", frame(1, [0x01, 0x00, 0x00, 0x00, 0x01]), frame(1, [0x01, 0x01, 0x01]))
        check("read past the last register (exception 2)", frame(1, [0x03, 0x00, 0x0E, 0x00, 0x04]),
              frame(1, [0x83, 0x02]))
        check("a function the device does not have (exception 1)", frame(1, [0x04, 0x00, 0x00, 0x00, 0x01]),
              frame(1, [0x84, 0x01]))
        check("a request for another unit", frame(9, [0x03, 0x00, 0x00, 0x00, 0x04]), b"", wait=0.5)
        check("a broadcast write, which nobody answers", frame(0, [0x06, 0x00, 0x03, 0x00, 0x2A]), b"", wait=0.5)
        check("read registers 0-3", read_four, frame(1, [0x03, 0x08, 0xAB, 0xCD, 0, 7, 0x12, 0x34, 0, 0x2A]))
        damaged = bytearray(read_four)
        damaged[2] ^= 0x40
        check("a request damaged on the wire", bytes(damaged), b"", wait=0.5)
        check("the next request", read_four, frame(1, [0x03, 0x08, 0xAB, 0xCD, 0, 7, 0x12, 0x34, 0, 0x2A]))
        # A hundred more, one after the other
        started = time.monotonic()
        for _ in range(100):
            if board.exchange(read_four, 5.0) != frame(1, [0x03, 0x08, 0xAB, 0xCD, 0, 7, 0x12, 0x34, 0, 0x2A]):
                failures += 1
        print("%-4s 100 more reads in %.1f s" % ("ok" if failures == 0 else "FAIL", time.monotonic() - started))
    finally:
        board.close()

    print("All exchanges went as expected." if failures == 0 else "%d exchange(s) went wrong." % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
