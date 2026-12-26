#!/usr/bin/env python3
"""Run the example in Espressif's QEMU and talk Modbus TCP to it.

    idf.py -D SDKCONFIG_DEFAULTS=sdkconfig.qemu -D SDKCONFIG=build-qemu/sdkconfig -B build-qemu build
    python3 test_in_qemu.py --build-dir build-qemu

Needs the ESP-IDF environment (idf.py and qemu-system-xtensa on the PATH) and nothing else: the Modbus client in here
is a socket and a few lines. The emulated board's port 502 is reached through a port of this machine.
"""

import argparse
import os
import signal
import socket
import statistics
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))


class Client:
    """A Modbus TCP client: one connection, requests numbered so that replies can be matched."""

    def __init__(self, port, timeout=5.0):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.transaction = 0

    def close(self):
        self.socket.close()

    def send(self, pdu, unit=1):
        self.transaction = (self.transaction + 1) & 0xFFFF
        self.socket.sendall(struct.pack(">HHHB", self.transaction, 0, len(pdu) + 1, unit) + pdu)
        return self.transaction

    def receive(self):
        """The next reply as (transaction, unit, pdu); None if the server closed the connection."""
        header = self._read(7)
        if header is None:
            return None
        transaction, protocol, length, unit = struct.unpack(">HHHB", header)
        assert protocol == 0 and 2 <= length <= 254, header.hex()
        return transaction, unit, self._read(length - 1)

    def ask(self, pdu, unit=1):
        sent = self.send(pdu, unit)
        transaction, replied_unit, reply = self.receive()
        assert transaction == sent and replied_unit == unit, (transaction, sent, replied_unit, unit)
        return reply

    def _read(self, count):
        data = b""
        while len(data) < count:
            part = self.socket.recv(count - len(data))
            if not part:
                return None
            data += part
        return data


def read_registers(function, address, count):
    return struct.pack(">BHH", function, address, count)


def registers(reply):
    assert reply[1] == len(reply) - 2, reply.hex()
    return list(struct.unpack(">%dH" % (reply[1] // 2), reply[2:]))


def wait_for_server(port, emulator, seconds):
    """The emulator's port answers before the board listens, so only a Modbus reply says that it is up."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if emulator.poll() is not None:
            raise SystemExit("The emulator exited with %d" % emulator.returncode)
        try:
            client = Client(port, timeout=2.0)
            try:
                if client.ask(read_registers(3, 0, 1)) is not None:
                    return
            finally:
                client.close()
        except (OSError, TypeError, AssertionError):
            time.sleep(0.5)
    raise SystemExit("No Modbus reply from the emulated board within %d s" % seconds)


def exchanges(port):
    client = Client(port)

    # Holding registers: written with function 16, read back with function 3
    values = [0x1234, 0xABCD, 7, 0xFFFF]
    reply = client.ask(struct.pack(">BHHB4H", 16, 0, 4, 8, *values))
    assert reply == struct.pack(">BHH", 16, 0, 4), reply.hex()
    assert registers(client.ask(read_registers(3, 0, 4))) == values
    print("ok  write and read holding registers")

    # Input registers: what the board publishes about itself
    time.sleep(1.5)  # they are updated once a second
    published = registers(client.ask(read_registers(4, 0, 8)))
    uptime = (published[0] << 16) | published[1]
    assert 1 <= uptime < 3600, published
    assert published[2] > 0, published  # free heap in kB
    assert published[4:8] == [10, 0, 2, 15], published  # the address QEMU's network gives its guest
    print("ok  input registers: up %d s, %d kB free, address %s" % (uptime, published[2],
                                                                      ".".join(map(str, published[4:8]))))

    # The coil
    assert client.ask(struct.pack(">BHH", 5, 0, 0xFF00)) == struct.pack(">BHH", 5, 0, 0xFF00)
    assert client.ask(struct.pack(">BHH", 1, 0, 8)) == bytes([1, 1, 1])
    assert client.ask(struct.pack(">BHH", 2, 0, 8)) == bytes([2, 1, 1])  # discrete input 0: has an address
    print("ok  write and read a coil, read the discrete inputs")

    # Device identification
    reply = client.ask(bytes([43, 14, 1, 0]))
    assert reply[:2] == bytes([43, 14]) and b"super_modbus" in reply and b"esp32-example" in reply, reply
    print("ok  device identification")

    # Errors are answered with exceptions
    assert client.ask(read_registers(3, 100, 1)) == bytes([0x83, 2])
    assert client.ask(bytes([0x41, 0])) == bytes([0xC1, 1])
    print("ok  exceptions for an address and a function that the device does not have")

    # One device behind the port: every unit id is answered
    assert registers(client.ask(read_registers(3, 2, 1), unit=77)) == [7]
    print("ok  another unit id")

    # Two requests in one packet get two replies, in order
    first = struct.pack(">HHHB", 500, 0, 6, 1) + read_registers(3, 0, 1)
    second = struct.pack(">HHHB", 501, 0, 6, 1) + read_registers(3, 1, 1)
    client.socket.sendall(first + second)
    assert client.receive() == (500, 1, bytes([3, 2, 0x12, 0x34]))
    assert client.receive() == (501, 1, bytes([3, 2, 0xAB, 0xCD]))
    print("ok  two requests in one packet")

    # A frame that is not Modbus TCP ends the connection, and the server goes on
    client.socket.sendall(struct.pack(">HHHB", 1, 0x7777, 6, 1) + read_registers(3, 0, 1))
    assert client.receive() is None
    client.close()
    print("ok  a connection that sends something else is closed")

    # Four clients at once (the example's limit), each with a register of its own
    clients = [Client(port) for _ in range(4)]
    for round_number in range(50):
        for index, each in enumerate(clients):
            each.send(struct.pack(">BHH", 6, 8 + index, round_number * 4 + index))
        for index, each in enumerate(clients):
            transaction, _, reply = each.receive()
            assert transaction == each.transaction
            assert reply == struct.pack(">BHH", 6, 8 + index, round_number * 4 + index), reply.hex()
    assert registers(clients[0].ask(read_registers(3, 8, 4))) == [49 * 4 + index for index in range(4)]
    print("ok  four clients at once, 200 requests")

    # A fifth is let in, and the one that has been silent the longest makes room: that is clients[1]
    for index in (1, 2, 3, 0):
        clients[index].ask(read_registers(3, 0, 1))
        time.sleep(0.05)
    fifth = Client(port)
    assert registers(fifth.ask(read_registers(3, 0, 1))) == [0x1234]
    assert clients[1].receive() is None
    assert registers(clients[0].ask(read_registers(3, 0, 1))) == [0x1234]
    print("ok  a fifth client displaces the one that was silent the longest")
    for each in clients + [fifth]:
        each.close()

    # How long a request takes, for the record: the emulator's network, not a board's
    client = Client(port)
    times = []
    for _ in range(300):
        start = time.perf_counter()
        client.ask(read_registers(3, 0, 10))
        times.append((time.perf_counter() - start) * 1000)
    client.close()
    times.sort()
    print("ok  300 requests on one connection: median %.2f ms, 99%% %.2f ms, longest %.2f ms" %
          (statistics.median(times), times[int(len(times) * 0.99)], times[-1]))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build-dir", required=True, help="where the example was built with sdkconfig.qemu")
    parser.add_argument("--port", type=int, default=15020, help="port of this machine that leads to the board's 502")
    parser.add_argument("--log", help="where to write what the board logs (default: <build dir>/qemu.log)")
    parser.add_argument("--master", help="also run this program against the board: the library's example_master")
    arguments = parser.parse_args()

    log_path = arguments.log or os.path.join(arguments.build_dir, "qemu.log")
    network = "-nic user,model=open_eth,hostfwd=tcp:127.0.0.1:%d-:502" % arguments.port
    command = ["idf.py", "-C", HERE, "-B", arguments.build_dir, "qemu", "--qemu-extra-args", network]
    with open(log_path, "wb") as log:
        # A session of its own, so that idf.py and the emulator it starts can be stopped together
        emulator = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
                                    start_new_session=True)
        try:
            wait_for_server(arguments.port, emulator, 120)
            exchanges(arguments.port)
            if arguments.master:
                subprocess.check_call([arguments.master, "tcp", "127.0.0.1", str(arguments.port)])
                print("ok  %s" % os.path.basename(arguments.master))
        except BaseException:
            log.flush()
            with open(log_path, "r", errors="replace") as written:
                sys.stderr.write("--- the board's log ---\n" + written.read()[-6000:] + "\n")
            raise
        finally:
            os.killpg(emulator.pid, signal.SIGTERM)
            emulator.wait()
    print("All exchanges went as expected.")


if __name__ == "__main__":
    main()
