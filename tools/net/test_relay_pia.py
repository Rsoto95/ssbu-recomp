"""Test of the relay's arena path (2026-12-01, ssbu_relay_v2.py PIA_REG / PIA_DATA): two game sockets on the loopback
register, a datagram addressed to the other's address arrives there with the sender's address in front; an unregistered
sender or receiver gets nothing through.

    python tools/net/test_relay_pia.py

Python 3.8+, standard library only."""
import asyncio
import os
import socket
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ssbu_relay_v2 as R     # noqa: E402

fails = 0


def check(what, ok, got=None):
    global fails
    if not ok:
        fails += 1
    print("%s %s%s" % ("ok  " if ok else "FAIL", what, "" if ok or got is None else ": %r" % (got,)))


def sock():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    s.setblocking(False)
    return s


async def recv(s, wait=0.3):
    loop = asyncio.get_running_loop()
    try:
        return await asyncio.wait_for(loop.sock_recv(s, 2048), wait)
    except asyncio.TimeoutError:
        return None


async def main():
    loop = asyncio.get_running_loop()
    transport, relay = await loop.create_datagram_endpoint(R.Relay, local_addr=("127.0.0.1", 0))
    at = transport.get_extra_info("sockname")
    a, b, c = sock(), sock(), sock()
    pa, pb = a.getsockname()[1], b.getsockname()[1]
    lo = socket.inet_aton("127.0.0.1")

    def data(to_port, body):
        return b"SU\x01" + bytes([R.T_PIA_DATA]) + lo + struct.pack(">H", to_port) + body

    a.sendto(data(pb, b"early"), at)
    check("before any registration nothing passes", await recv(b, 0.2) is None)
    for s, p in ((a, pa), (b, pb)):
        s.sendto(b"SU\x01" + bytes([R.T_PIA_REG]) + struct.pack(">H", p), at)
    check("PIA_REG is answered with PIA_ACK", await recv(a) == b"SU\x01" + bytes([R.T_PIA_ACK]))
    await recv(b)
    a.sendto(data(pb, b"\x32\xab\x98\x64hello"), at)
    got = await recv(b)
    check("a datagram reaches the other registered socket, with the sender's address in front",
          got == b"SU\x01" + bytes([R.T_PIA_DATA]) + lo + struct.pack(">H", pa) + b"\x32\xab\x98\x64hello", got)
    b.sendto(data(pa, b"back"), at)
    got = await recv(a)
    check("and back", got is not None and got.endswith(b"back") and struct.unpack(">H", got[8:10])[0] == pb, got)
    c.sendto(data(pb, b"stranger"), at)
    check("an unregistered sender gets nothing through", await recv(b, 0.2) is None)
    a.sendto(data(c.getsockname()[1], b"to nobody"), at)
    check("nothing to an unregistered port when one address has several sockets", await recv(c, 0.2) is None)
    check("the counters", relay.stats["pia_passed"] == 2 and relay.stats["pia_dropped"] == 3, relay.stats)
    transport.close()
    print("arena relay test: %s" % ("all passed" if not fails else "%d FAILED" % fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
