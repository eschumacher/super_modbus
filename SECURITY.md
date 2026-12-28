# Security

## Reporting a vulnerability

Please report it privately, not in a public issue: on the repository's **Security** tab, choose **Report a
vulnerability**. Say what you found, which version, and how to reproduce it; an input that triggers it is the most
useful thing you can send.

Every report is read and answered. A confirmed fault is fixed in a new patch version, and the changelog and the
advisory name whoever reported it, unless they would rather not be named.

## Supported versions

Fixes go into the latest release. Before 1.0 that is the latest minor version (now 0.4.x); older ones are not
maintained.

## What counts

The library reads bytes that somebody else sent. Anything those bytes can make it do beyond answering a Modbus
request is a vulnerability:

- reading or writing memory out of bounds, a crash, undefined behaviour;
- a loop that does not end, or memory or connections that grow without the limits the documentation states
  (`TcpServer::SetMaxClients()`, `SetIdleTimeout()`);
- a request that reaches data the application did not publish;
- one client of a `TcpServer` able to stop the others from being served.

This is tested for on every change: fuzz targets for everything that parses bytes from the wire, the whole test
suite under the address, undefined-behaviour and thread sanitizers, and a soak test with clients that misbehave on
purpose.

## What Modbus does not give you

These are properties of the protocol, not faults of this library, and they decide where a Modbus port may be
reachable from:

- **No authentication and no authorisation.** Whoever can reach a server can read everything it publishes and
  write everything it lets anyone write.
- **No encryption and no integrity** beyond a checksum against line noise. Whoever is on the path can read and
  change the traffic.

So do not make a Modbus port reachable from the internet, or from any network whose members you would not hand the
device's controls. What the library gives you to narrow it down:

- `TcpServer::Listen()` takes the address to listen on: `127.0.0.1` or one interface, where `0.0.0.0` is not
  needed.
- `TcpServer::SetAccept()` asks a function of yours, with the client's address, whether it may connect.
- `TcpServer::SetOnRequest()` asks a function of yours about every request, with the client that sent it: that is
  where to let some clients read and only others write.
- Registers and coils that are not added to a slave do not exist for clients, and a `core::DataModel` of your own
  decides request by request.

Where more is needed, put the traffic in a tunnel that authenticates and encrypts (a VPN, or TLS in front of the
port). The library has no TLS of its own, and does not implement the Modbus/TCP Security protocol (port 802); a
`ByteTransport` on your TLS library is the place for it.
