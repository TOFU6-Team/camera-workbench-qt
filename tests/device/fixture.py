"""A synthetic, one-connection camera peer. No access to device settings or accounts."""

from functools import reduce
import hashlib
import operator
import socket
import time

HOST = "127.0.0.1"
PORT = 8888
CASES = (
    "plain", "success", "slow", "noisy", "login", "denied", "rejected",
    "limited", "badxor", "badmodel", "malformed", "unknown", "empty",
    "utf8", "nul", "timeout", "model_timeout", "closed", "partial", "cancel",
)
VERSION = b"2.1.4.0SWB0002ALG0003DEV0004" + bytes(22)


def check(condition, message):
    # Keep checks enabled under python -O and avoid logging packet contents.
    if not condition:
        raise AssertionError(message)


def packet(cmd, payload=b"", reserved=b"\0\0", damaged=False):
    body = reserved + bytes.fromhex(cmd) + len(payload).to_bytes(2, "big") + payload
    check_byte = reduce(operator.xor, body, 0) ^ int(damaged)
    return b"\xeb\x90\0" + body + bytes([check_byte]) + b"\xfa\x90"


def request(stream, cmd, payload=b""):
    expected = packet(cmd, payload)
    # Check the nine-byte header before reading the expected payload and trailer.
    check(stream.read(9) == expected[:9], "unexpected command or length for " + cmd)
    check(stream.read(len(expected) - 9) == expected[9:], "request did not match " + cmd)


def expect_eof(stream):
    try:
        check(stream.read(1) == b"", "unexpected command after end of session")
    except ConnectionResetError:
        pass


def send_parts(peer, data):
    # Split the bytes at different positions and let TCP choose its own read boundaries.
    for count in (1, 4, 6, 2, 11, 1):
        if not data:
            break
        peer.sendall(data[:count])
        data = data[count:]
        time.sleep(0.011)
    if data:
        peer.sendall(data)


def serve(peer, stream, case, user, password, interrupt):
    """Validate exact CLI commands and return only the specified synthetic replies."""
    check(peer.getpeername()[0] == HOST, "expected a loopback client")
    peer.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    if case in ("login", "denied"):
        # The original wire format expects a one-byte Latin-1 length and 32 ASCII digits.
        name = user.encode("latin-1")
        digest = hashlib.md5(password.encode("latin-1"), usedforsecurity=False).hexdigest()
        payload = b"127.000.000.0018888" + bytes([len(name)]) + name + digest.encode("ascii")
        request(stream, "0A01", payload)
        if case == "denied":
            peer.sendall(packet("0A01", b"\x03"))
            return expect_eof(stream)
        send_parts(peer, packet("0A01", b"\0"))

    request(stream, "0E05")
    if case == "closed":
        return
    if case == "cancel":
        # Signal the test child only after its connection and first read request.
        interrupt()
        return expect_eof(stream)
    if case in ("timeout", "rejected"):
        if case == "rejected":
            peer.sendall(packet("0E05", b"\x03"))
        request(stream, "0B1E")
        if case == "rejected":
            peer.sendall(packet("0B1E", b"\x03"))
        return expect_eof(stream)

    fields = VERSION
    if case == "empty":
        fields = bytes(50)
    elif case == "nul":
        fields = fields[:14] + b"AX\0ZZZZ" + fields[21:]
    elif case == "utf8":
        fields = fields[:14] + b"\xfe\xffABCDE" + fields[21:]
    elif case == "malformed":
        fields = fields[:-1]

    version = packet("0E05", b"\0" + fields, damaged=case == "badxor")
    heartbeat = packet("0A03", b"\0\x0f")
    if case == "partial":
        peer.sendall(version[:13])
        return
    if case in ("success", "noisy"):
        if case == "noisy":
            peer.sendall(b"\x99\x98")
        send_parts(peer, heartbeat + version + heartbeat)
    else:
        if case == "slow":
            time.sleep(0.35)
        peer.sendall(version)

    request(stream, "0B1E")
    if case == "model_timeout":
        return expect_eof(stream)
    value = 0xfe if case == "unknown" else 0x25
    payload = b"\x07" if case == "limited" else bytes([0, value])
    reserved = b"\x34\x1a" if case in ("success", "unknown") else b"\0\0"
    model = packet("0B1E", payload, reserved, damaged=case == "badmodel")
    if case == "success":
        send_parts(peer, heartbeat + model)
    else:
        peer.sendall(model)

    if case == "login":
        request(stream, "0A02")
        try:
            peer.sendall(packet("0A02", b"\0"))
        except (ConnectionResetError, BrokenPipeError):
            pass
    expect_eof(stream)
