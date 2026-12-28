#!/usr/bin/env python3
"""Interoperability test against an independent Modbus implementation (pymodbus).

The library's own master and slave agree with each other by construction: they share one core. This script checks
them against somebody else's reading of the specification, in both directions and over TCP and RTU:

  1. example_master (TcpMaster)        ->  pymodbus TCP server
  2. pymodbus TCP client               ->  example_slave (TcpSlave), example_tcp_server (TcpServer) and
                                           example_core_tcp_server (the core alone)
  3. raw sockets                       ->  both of those servers: split, pipelined and concurrent requests
  4. example_master (RtuMaster)        ->  pymodbus RTU server, over a pseudo-terminal pair
  5. pymodbus RTU client               ->  testable_slave (RtuSlave), over a pseudo-terminal pair
  6. pymodbus TCP clients              ->  example_gateway  ->  testable_slave on the pseudo-terminal pair
  7. pymodbus TCP client               ->  example_tcp_units (TcpServer with two units and a request function)
  8. pymodbus RTU-over-TCP client      ->  example_tcp_server rtu (TcpServer with RTU framing)
     pymodbus UDP client               ->  example_udp_server (UdpServer)

Usage: test_interop_pymodbus.py [build_dir]      (default: build)
Needs: pip install pymodbus==3.17.0 pyserial; socat for parts 4 and 5 (skipped with a notice if missing).
"""

import asyncio
import logging
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

from pymodbus import FramerType
from pymodbus.client import ModbusSerialClient, ModbusTcpClient, ModbusUdpClient
from pymodbus.exceptions import ModbusException
from pymodbus.datastore import ModbusDeviceContext, ModbusSequentialDataBlock, ModbusServerContext
from pymodbus.server import StartAsyncSerialServer, StartAsyncTcpServer

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
FAILURES = []
PROCESSES = []


def check(what, condition, detail=""):
    print(("  ok    " if condition else "  FAIL  ") + what + (f": {detail}" if detail and not condition else ""))
    if not condition:
        FAILURES.append(what)


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def wait_for_port(port, seconds=5.0):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return True
        except OSError:
            time.sleep(0.05)
    return False


def start(*command):
    process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    PROCESSES.append(process)
    return process


def stop(process):
    process.terminate()
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        process.kill()
    PROCESSES.remove(process)


def make_context():
    """A pymodbus datastore with 200 of everything, all zero.

    The blocks start at address 1 because pymodbus adds one to every address before it looks into a block.
    """
    device = ModbusDeviceContext(
        di=ModbusSequentialDataBlock(1, [0] * 200),
        co=ModbusSequentialDataBlock(1, [0] * 200),
        hr=ModbusSequentialDataBlock(1, [0] * 200),
        ir=ModbusSequentialDataBlock(1, [0] * 200),
    )
    return ModbusServerContext(devices=device, single=True)


def serve_in_background(coroutine_factory):
    """Run a pymodbus server on its own event loop in a daemon thread."""
    def run():
        try:
            asyncio.run(coroutine_factory())
        except Exception as error:  # the thread dies with the process; report why it stopped early
            print(f"  (pymodbus server stopped: {error})")
    threading.Thread(target=run, daemon=True).start()


def check_what_the_master_wrote(client):
    """Ask the pymodbus server, through a pymodbus client, what example_master left behind."""
    check("pymodbus client connects to the pymodbus server", client.connect())
    response = client.read_holding_registers(0, count=1, device_id=1)
    check("the server holds register 0 = 215", not response.isError() and response.registers == [215])
    response = client.read_holding_registers(10, count=4, device_id=1)
    check("the server holds registers 10-13", not response.isError() and response.registers == [0xAB34, 0x5678, 1, 2])
    response = client.read_coils(0, count=5, device_id=1)
    check("the server holds coils 0-4", not response.isError() and response.bits[:5] == [True, True, False, True, True])
    client.close()


def run_master(*arguments):
    result = subprocess.run([os.path.join(BUILD, "example_master"), *arguments], capture_output=True, text=True,
                            timeout=60)
    check("example_master reports success", result.returncode == 0, "\n" + result.stdout + result.stderr)


# ----------------------------------------------------------------------------------------------------------------------

def master_against_pymodbus_tcp():
    print("\n1. example_master (TCP) against a pymodbus server")
    port = free_port()
    context = make_context()
    serve_in_background(lambda: StartAsyncTcpServer(context=context, address=("127.0.0.1", port)))
    if not wait_for_port(port):
        check("pymodbus server started", False)
        return
    run_master("tcp", "127.0.0.1", str(port), "1")
    check_what_the_master_wrote(ModbusTcpClient("127.0.0.1", port=port, timeout=2))


def exercise(client, unit, what):
    """The same requests against any server, through a pymodbus client."""
    def ok(response):
        return not response.isError()

    response = client.write_register(5, 0xBEEF, device_id=unit)
    check(f"{what}: write single register", ok(response))
    response = client.read_holding_registers(5, count=1, device_id=unit)
    check(f"{what}: read it back", ok(response) and response.registers == [0xBEEF])

    values = [(i * 7919) & 0xFFFF for i in range(1, 51)]
    check(f"{what}: write 50 registers", ok(client.write_registers(20, values, device_id=unit)))
    response = client.read_holding_registers(20, count=50, device_id=unit)
    check(f"{what}: read them back", ok(response) and response.registers == values)

    check(f"{what}: mask write", ok(client.mask_write_register(address=5, and_mask=0x00FF, or_mask=0x1200,
                                                                device_id=unit)))
    response = client.read_holding_registers(5, count=1, device_id=unit)
    check(f"{what}: mask write result", ok(response) and response.registers == [0x12EF])

    response = client.readwrite_registers(read_address=20, read_count=3, write_address=21, values=[111, 222],
                                          device_id=unit)
    check(f"{what}: read/write multiple registers (write happens first)",
          ok(response) and response.registers == [values[0], 111, 222])

    check(f"{what}: write single coil", ok(client.write_coil(3, True, device_id=unit)))
    pattern = [True, False, True, True, False, False, True, False, True, True, True]
    check(f"{what}: write 11 coils", ok(client.write_coils(4, pattern, device_id=unit)))
    response = client.read_coils(3, count=12, device_id=unit)
    check(f"{what}: read coils back", ok(response) and response.bits[:12] == [True] + pattern)

    check(f"{what}: read input registers", ok(client.read_input_registers(0, count=2, device_id=unit)))
    check(f"{what}: read discrete inputs", ok(client.read_discrete_inputs(0, count=1, device_id=unit)))

    response = client.read_holding_registers(60000, count=1, device_id=unit)
    check(f"{what}: unmapped address gives exception 2",
          response.isError() and getattr(response, "exception_code", None) == 2)
    response = client.read_holding_registers(0, count=125, device_id=unit) if what.endswith("core") else None
    if response is not None:
        check(f"{what}: largest read (125 registers)", ok(response) and len(response.registers) == 125)


def identification(client, unit, what, expected):
    """Read the device identification the way pymodbus does, following "more follows" by hand."""
    response = client.read_device_information(read_code=1, object_id=0, device_id=unit)
    check(f"{what}: basic device identification",
          not response.isError() and {key: response.information[key] for key in (0, 1, 2)} == expected,
          repr(getattr(response, "information", response)))
    objects = {}
    start = 0
    for _ in range(8):
        response = client.read_device_information(read_code=3, object_id=start, device_id=unit)
        if response.isError():
            break
        objects.update(response.information)
        if response.more_follows != 0xFF:
            break
        start = response.next_object_id
    return objects


def pymodbus_against_tcp_servers():
    print("\n2. pymodbus client against the library's TCP servers")
    for program, what in (("example_slave", "TcpSlave"), ("example_tcp_server", "TcpServer core"),
                          ("example_core_tcp_server", "core")):
        port = free_port()
        server = start(os.path.join(BUILD, program), str(port))
        if not wait_for_port(port):
            check(f"{program} started", False)
            stop(server)
            continue
        client = ModbusTcpClient("127.0.0.1", port=port, timeout=2)
        check(f"{what}: connect", client.connect())
        exercise(client, 1, what)
        if program == "example_slave":
            objects = identification(client, 1, what, {0: b"Super Modbus", 1: b"THERMO-1", 2: b"1.0"})
            check(f"{what}: every identification object", objects.get(4) == b"Example thermostat" and len(objects) == 4,
                  repr(objects))
            response = client.read_device_information(read_code=4, object_id=1, device_id=1)
            check(f"{what}: one identification object",
                  not response.isError() and response.information == {1: b"THERMO-1"})
            response = client.read_device_information(read_code=4, object_id=6, device_id=1)
            check(f"{what}: an object it does not have gives exception 2",
                  response.isError() and response.exception_code == 2)
        else:
            response = client.read_device_information(read_code=1, object_id=0, device_id=1)
            check(f"{what}: no identification gives exception 1", response.isError() and response.exception_code == 1)
        # All of them are set up to answer whatever unit id the client uses, 0 and 255 included
        for unit in (0, 255, 17):
            response = client.read_holding_registers(5, count=1, device_id=unit)
            check(f"{what}: unit id {unit} is answered", not response.isError() and response.registers == [0x12EF])
        client.close()
        stop(server)


def mbap(transaction, unit, pdu):
    return struct.pack(">HHHB", transaction, 0, len(pdu) + 1, unit) + pdu


def receive(connection, count):
    data = b""
    while len(data) < count:
        chunk = connection.recv(count - len(data))
        if not chunk:
            break
        data += chunk
    return data


def raw_tcp_against_servers():
    for program in ("example_tcp_server", "example_core_tcp_server"):
        raw_tcp_against(program)


def raw_tcp_against(program):
    print(f"\n3. Raw TCP against {program}: what a stream can do to requests")
    port = free_port()
    server = start(os.path.join(BUILD, program), str(port))
    if not wait_for_port(port):
        check(f"{program} started", False)
        stop(server)
        return

    write = bytes([0x06, 0x00, 0x01, 0x12, 0x34])
    read = bytes([0x03, 0x00, 0x01, 0x00, 0x01])
    with socket.create_connection(("127.0.0.1", port), timeout=2) as connection:
        # A request that arrives in two pieces
        request = mbap(1, 1, write)
        connection.sendall(request[:4])
        time.sleep(0.1)
        connection.sendall(request[4:])
        check("a request split in two is answered once it is complete", receive(connection, 12) == request)

        # Three requests in one segment
        connection.sendall(mbap(2, 1, read) + mbap(3, 1, read) + mbap(4, 1, read))
        replies = receive(connection, 33)
        expected = b"".join(mbap(i, 1, bytes([0x03, 0x02, 0x12, 0x34])) for i in (2, 3, 4))
        check("three requests sent at once get three replies in order", replies == expected, replies.hex())

    # Many clients at once, each with a register of its own, their requests interleaved
    clients = [socket.create_connection(("127.0.0.1", port), timeout=2) for _ in range(20)]
    for index, connection in enumerate(clients):
        connection.sendall(mbap(index, 1, struct.pack(">BHH", 0x06, 100 + index, 1000 + index)))
    for index, connection in enumerate(clients):
        receive(connection, 12)
        connection.sendall(mbap(index, 1, struct.pack(">BHH", 0x03, 100 + index, 1)))
    answers = [receive(connection, 11) for connection in clients]
    check("20 simultaneous clients each read back their own value",
          answers == [mbap(i, 1, struct.pack(">BBH", 0x03, 2, 1000 + i)) for i in range(20)])

    # A client that does not speak Modbus is dropped without disturbing the others
    with socket.create_connection(("127.0.0.1", port), timeout=2) as stranger:
        stranger.sendall(b"GET / HTTP/1.1\r\n\r\n")
        check("a connection that is not Modbus is closed", receive(stranger, 1) == b"")
    clients[0].sendall(mbap(99, 1, read))
    check("and the others carry on", receive(clients[0], 11) == mbap(99, 1, bytes([0x03, 0x02, 0x12, 0x34])))
    for connection in clients:
        connection.close()
    stop(server)


def with_serial_pair(body):
    """Call body(port_a, port_b) with the two ends of a pseudo-terminal pair.

    The pymodbus side opens its end without parity: a pseudo-terminal carries bytes, not bits, so the setting changes
    nothing on the wire, and some kernels refuse to set parity on one.
    """
    if shutil.which("socat") is None:
        print("  (skipped: socat is not installed)")
        return
    directory = tempfile.mkdtemp(prefix="modbus-interop-")
    ends = [os.path.join(directory, name) for name in ("a", "b")]
    socat = start("socat", f"pty,raw,echo=0,link={ends[0]}", f"pty,raw,echo=0,link={ends[1]}")
    try:
        deadline = time.monotonic() + 5
        while not all(os.path.exists(end) for end in ends) and time.monotonic() < deadline:
            time.sleep(0.05)
        if all(os.path.exists(end) for end in ends):
            body(*ends)
        else:
            check("socat created the serial pair", False)
    finally:
        stop(socat)
        shutil.rmtree(directory, ignore_errors=True)


def master_against_pymodbus_rtu():
    print("\n4. example_master (RTU) against a pymodbus server")

    def body(ours, theirs):
        context = make_context()
        serve_in_background(lambda: StartAsyncSerialServer(context=context, port=theirs, framer=FramerType.RTU,
                                                           baudrate=19200, parity="N"))
        time.sleep(1.0)  # there is no port to probe; give the server time to open the terminal
        run_master("rtu", ours, "19200", "1")
        check_what_the_master_wrote(ModbusSerialClient(ours, framer=FramerType.RTU, baudrate=19200, parity="N",
                                                       timeout=2))

    with_serial_pair(body)


def pymodbus_against_rtu_slave():
    print("\n5. pymodbus RTU client against testable_slave (RtuSlave)")

    def body(ours, theirs):
        slave = start(os.path.join(BUILD, "testable_slave"), ours, "19200", "1")
        time.sleep(0.5)
        client = ModbusSerialClient(theirs, framer=FramerType.RTU, baudrate=19200, parity="N", timeout=2)
        check("RtuSlave: open the port", client.connect())
        exercise(client, 1, "RtuSlave")
        response = client.report_device_id(device_id=1)
        check("RtuSlave: report server id", not response.isError())
        response = client.diag_query_data(msg=b"\xa5\x37", device_id=1)
        check("RtuSlave: diagnostics echo", not response.isError())
        # Over RTU the receiver has to find the end of these responses from the objects in them
        objects = identification(client, 1, "RtuSlave", {0: b"Super Modbus", 1: b"testable_slave", 2: b"1.0"})
        check("RtuSlave: identification that takes several responses",
              objects.get(5) == b"m" * 200 and objects.get(0x80) == b"x" * 100 and len(objects) == 5, repr(objects))
        client.close()
        stop(slave)

    with_serial_pair(body)


def pymodbus_through_the_gateway():
    print("\n6. pymodbus TCP clients through example_gateway to testable_slave (RtuSlave)")

    def body(slave_end, gateway_end):
        port = free_port()
        slave = start(os.path.join(BUILD, "testable_slave"), slave_end, "19200", "1")
        time.sleep(0.5)
        gateway = start(os.path.join(BUILD, "example_gateway"), gateway_end, "19200", str(port))
        if not wait_for_port(port):
            check("example_gateway started", False)
            stop(gateway)
            stop(slave)
            return
        client = ModbusTcpClient("127.0.0.1", port=port, timeout=3)
        check("gateway: connect", client.connect())
        exercise(client, 1, "gateway")
        objects = identification(client, 1, "gateway", {0: b"Super Modbus", 1: b"testable_slave", 2: b"1.0"})
        check("gateway: identification that takes several responses", len(objects) == 5, repr(objects))
        response = client.report_device_id(device_id=1)
        check("gateway: a function code the gateway knows nothing about passes through", not response.isError())

        # Nobody is unit 7: the gateway says so itself, after the second it gives a device to answer
        started = time.monotonic()
        response = client.read_holding_registers(0, count=1, device_id=7)
        waited = time.monotonic() - started
        check("gateway: a unit that does not answer gives exception 0x0B",
              response.isError() and getattr(response, "exception_code", None) == 0x0B, repr(response))
        check("gateway: ... after the response timeout of one second", 0.9 < waited < 1.5, f"{waited:.2f} s")
        response = client.read_holding_registers(5, count=1, device_id=1)
        check("gateway: and the line is free again", not response.isError() and response.registers == [0x12EF])

        # Requests from several clients at once, and three from one of them, queue for the one line.
        # Each answer goes back to its own client under its own transaction id.
        read = [struct.pack(">BHH", 0x03, 20 + index, 1) for index in range(8)]
        clients = [socket.create_connection(("127.0.0.1", port), timeout=3) for _ in range(6)]
        clients[0].sendall(mbap(100, 1, read[0]) + mbap(101, 1, read[6]) + mbap(102, 1, read[7]))
        for index, connection in enumerate(clients[1:], start=1):
            connection.sendall(mbap(100 + 10 * index, 1, read[index]))
        expected = client.read_holding_registers(20, count=8, device_id=1).registers

        def answer(transaction, index):
            return mbap(transaction, 1, struct.pack(">BBH", 0x03, 2, expected[index]))

        check("gateway: three requests sent at once by one client are answered in order",
              receive(clients[0], 33) == answer(100, 0) + answer(101, 6) + answer(102, 7))
        check("gateway: five more clients each get their own answer",
              [receive(connection, 11) for connection in clients[1:]]
              == [answer(100 + 10 * index, index) for index in range(1, 6)])

        # A broadcast is passed on and not answered; the next request finds the line free
        clients[1].sendall(mbap(7, 0, struct.pack(">BHH", 0x06, 30, 0x4321)))
        clients[1].sendall(mbap(8, 1, struct.pack(">BHH", 0x03, 30, 1)))
        check("gateway: a broadcast reaches the device and only the request after it is answered",
              receive(clients[1], 11) == mbap(8, 1, struct.pack(">BBH", 0x03, 2, 0x4321)))

        # A client that leaves with a request on the line does not disturb the others
        clients[2].sendall(mbap(1, 7, read[0]))
        clients[2].close()
        clients[3].sendall(mbap(2, 1, read[3]))
        check("gateway: a client that leaves before its answer does not hold up the next",
              receive(clients[3], 11) == answer(2, 3))
        with socket.create_connection(("127.0.0.1", port), timeout=3) as stranger:
            stranger.sendall(b"GET / HTTP/1.1\r\n\r\n")
            check("gateway: a connection that is not Modbus is closed", receive(stranger, 1) == b"")
        for connection in clients:
            connection.close()
        client.close()
        stop(gateway)
        stop(slave)

    with_serial_pair(body)


def pymodbus_against_several_units():
    print("\n7. pymodbus client against two units behind one port (example_tcp_units)")
    port = free_port()
    server = start(os.path.join(BUILD, "example_tcp_units"), str(port))
    if not wait_for_port(port):
        check("example_tcp_units started", False)
        stop(server)
        return
    client = ModbusTcpClient("127.0.0.1", port=port, timeout=2)
    check("units: connect", client.connect())
    pump = client.read_holding_registers(0, count=2, device_id=1)
    tank = client.read_holding_registers(0, count=2, device_id=2)
    check("units: unit 1 answers with its own registers", not pump.isError() and pump.registers == [1, 1450],
          repr(pump))
    check("units: unit 2 answers with its own registers", not tank.isError() and tank.registers == [0, 620],
          repr(tank))
    response = client.write_register(1, 750, device_id=2)
    check("units: a write to unit 2 is carried out", not response.isError(), repr(response))
    pump = client.read_holding_registers(1, count=1, device_id=1)
    tank = client.read_holding_registers(1, count=1, device_id=2)
    check("units: ... by unit 2 and not by unit 1",
          not pump.isError() and pump.registers == [1450] and not tank.isError() and tank.registers == [750])
    for unit in (9, 0, 255):
        response = client.read_holding_registers(0, count=1, device_id=unit)
        check(f"units: unit {unit}, which is not there, gives exception 0x0A",
              response.isError() and getattr(response, "exception_code", None) == 0x0A, repr(response))
    # Two clients, each asking another unit, interleaved: each answer comes from the unit that was asked
    clients = [socket.create_connection(("127.0.0.1", port), timeout=2) for _ in range(2)]
    read = struct.pack(">BHH", 0x03, 1, 1)
    for round_number in range(20):
        for index, connection in enumerate(clients):
            connection.sendall(mbap(round_number, index + 1, read))
    expected = [1450, 750]
    answers = [receive(connection, 11 * 20) for connection in clients]
    check("units: two clients asking a unit each get that unit's answers",
          answers == [b"".join(mbap(n, index + 1, struct.pack(">BBH", 0x03, 2, expected[index])) for n in range(20))
                      for index in range(2)])
    for connection in clients:
        connection.close()
    client.close()
    stop(server)


def wait_for_udp_port(port, seconds=5.0):
    """A UDP port cannot be connected to: ask until something answers."""
    deadline = time.monotonic() + seconds
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.settimeout(0.2)
        while time.monotonic() < deadline:
            try:
                probe.sendto(mbap(0, 1, struct.pack(">BHH", 0x04, 0, 1)), ("127.0.0.1", port))
                probe.recvfrom(512)
                return True
            except OSError:
                time.sleep(0.05)
    return False


def pymodbus_against_rtu_over_tcp_and_udp():
    print("\n8. pymodbus client against TcpServer with RTU and with ASCII framing, and against UdpServer")
    port = free_port()
    server = start(os.path.join(BUILD, "example_tcp_server"), str(port), "rtu")
    if wait_for_port(port):
        client = ModbusTcpClient("127.0.0.1", port=port, framer=FramerType.RTU, timeout=2, retries=0)
        check("RTU over TCP: connect", client.connect())
        exercise(client, 1, "RTU over TCP")
        # A unit id is an address on a line here: nobody answers for another, and the next request is served
        logging.getLogger("pymodbus").setLevel(logging.CRITICAL)  # it would print all it has received so far
        try:
            response = client.read_holding_registers(5, count=1, device_id=17)
            silent = response.isError()
        except ModbusException:
            silent = True
        logging.getLogger("pymodbus").setLevel(logging.NOTSET)
        check("RTU over TCP: a unit that is not there does not answer", silent)
        if not client.connected:
            client.connect()
        response = client.read_holding_registers(5, count=1, device_id=1)
        check("RTU over TCP: ... and the unit that is there still does",
              not response.isError() and response.registers == [0x12EF], repr(response))
        client.close()
    else:
        check("example_tcp_server rtu started", False)
    stop(server)

    port = free_port()
    server = start(os.path.join(BUILD, "example_tcp_server"), str(port), "ascii")
    if wait_for_port(port):
        client = ModbusTcpClient("127.0.0.1", port=port, framer=FramerType.ASCII, timeout=2, retries=0)
        check("ASCII over TCP: connect", client.connect())
        exercise(client, 1, "ASCII over TCP")
        client.close()
    else:
        check("example_tcp_server ascii started", False)
    stop(server)

    port = free_port()
    server = start(os.path.join(BUILD, "example_udp_server"), str(port))
    if wait_for_udp_port(port):
        client = ModbusUdpClient("127.0.0.1", port=port, timeout=2)
        check("UDP: connect", client.connect())
        exercise(client, 1, "UDP")
        for unit in (0, 255, 17):
            response = client.read_holding_registers(5, count=1, device_id=unit)
            check(f"UDP: unit id {unit} is answered", not response.isError() and response.registers == [0x12EF])
        # Two clients at once: each gets its own answers, by the address it asked from
        sockets = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2)]
        answers = []
        for index, sender in enumerate(sockets):
            sender.settimeout(2)
            sender.sendto(mbap(100 + index, 1, struct.pack(">BHH", 0x03, 20 + index, 1)), ("127.0.0.1", port))
        for index, sender in enumerate(sockets):
            answers.append(sender.recvfrom(512)[0])
            sender.close()
        values = [7919, 111]  # what exercise() left in registers 20 and 21
        check("UDP: two clients each get the answer to their own request",
              answers == [mbap(100 + index, 1, struct.pack(">BBH", 0x03, 2, values[index])) for index in range(2)],
              repr(answers))
        client.close()
    else:
        check("example_udp_server started", False)
    stop(server)


def main():
    for program in ("example_master", "example_slave", "example_tcp_server", "example_tcp_units",
                    "example_udp_server", "example_gateway", "testable_slave"):
        if not os.path.exists(os.path.join(BUILD, program)):
            print(f"{os.path.join(BUILD, program)} not found: build the examples first (cmake -DBUILD_EXAMPLES=ON)")
            return 2
    try:
        for part in (master_against_pymodbus_tcp, pymodbus_against_tcp_servers, raw_tcp_against_servers,
                     master_against_pymodbus_rtu, pymodbus_against_rtu_slave, pymodbus_through_the_gateway,
                     pymodbus_against_several_units, pymodbus_against_rtu_over_tcp_and_udp):
            try:
                part()
            except (ModbusException, OSError, subprocess.SubprocessError) as error:
                # pymodbus raises when nothing answers at all; that is a failed check, not a reason to stop
                check(f"{part.__name__} ran to the end", False, repr(error))
    finally:
        for process in list(PROCESSES):
            stop(process)
    print(f"\n{len(FAILURES)} check(s) failed" if FAILURES else "\nAll interoperability checks passed")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
