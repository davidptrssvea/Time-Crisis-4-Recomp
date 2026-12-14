"""Two-cabinet transport. Local cabinets share a ring pair, LAN peers mirror one ring each."""

import hmac
import ipaddress
import mmap
import secrets
import socket
import struct
import threading
import time
import uuid

COUNT = 128
SLOT = 64 + 1024
RING = 16 + COUNT * SLOT
PORT = 8020
HELLO = b"TC4-R16-1"
U32 = struct.Struct("<I")
HEADER = struct.Struct("<6I")


def session():
    name = "Local\\TC4-" + uuid.uuid4().hex
    return name, mmap.mmap(-1, 2 * RING + 8 + 96, tagname=name)


def private_address(host):
    addr = ipaddress.IPv4Address(host.strip())
    if not (
        addr.is_loopback
        or any(
            addr in ipaddress.ip_network(net)
            for net in ("10.0.0.0/8", "192.168.0.0/16", "172.16.0.0/12", "169.254.0.0/16")
        )
    ):
        raise ValueError("Enter a local IPv4 address.")
    return str(addr)


def exact(sock, size):
    data = bytearray()
    while len(data) < size:
        block = sock.recv(size - len(data))
        if not block:
            raise ConnectionError("The other player disconnected.")
        data.extend(block)
    return bytes(data)


def authenticate(sock, code, host):
    """Prove possession of the one-session code without sending it over the LAN."""
    code = code.strip().encode("ascii")
    if len(code) < 16 or len(code) > 80:
        raise ValueError("Check your connection code.")
    sock.settimeout(8)
    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    nonce = secrets.token_bytes(32)
    sock.sendall(HELLO + nonce)
    if exact(sock, len(HELLO)) != HELLO:
        raise ValueError("Link Play version mismatch.")
    other = exact(sock, 32)
    seed = hmac.digest(code, HELLO + (nonce + other if host else other + nonce), "sha256")

    def mac(label):
        return hmac.digest(seed, label, "sha256")

    if not host:
        sock.sendall(mac(b"join"))
    if not hmac.compare_digest(exact(sock, 32), mac(b"join" if host else b"host")):
        raise ValueError("Incorrect connection code.")
    if host:
        sock.sendall(mac(b"host"))
    sock.settimeout(30)
    keys = (mac(b"1"), mac(b"2"))
    return keys if host else keys[::-1]


def sync_chapter(sock, keys, host, chapter, count):
    """One authenticated start selection, before the two packet relays run."""
    label = b"TC4 chapter"
    if host:
        if not 0 <= chapter < count:
            raise ValueError("Invalid starting chapter.")
        data = bytes([chapter])
        sock.sendall(data + hmac.digest(keys[0], label + data, "sha256"))
    else:
        data = exact(sock, 1)
        if not hmac.compare_digest(exact(sock, 32), hmac.digest(keys[1], label + data, "sha256")) or data[0] >= count:
            raise ValueError("Invalid starting chapter.")
    return data[0]


def validate(packet):
    if not 80 <= len(packet) <= SLOT:
        raise ValueError("Invalid packet size.")
    total, reserved, _, _, offset, size = HEADER.unpack_from(packet)
    if total != len(packet) or offset != 64 or size != total - 64 or reserved or any(packet[24:64]):
        raise ValueError("Invalid Link Play packet.")


class Relay:
    def __init__(self, sock, keys, memory, side):
        self.socket = sock
        self.keys = keys
        self.mem = memory
        self.tx = RING * (side - 1)
        self.rx = RING - self.tx
        self.stop = threading.Event()
        self.error = None
        self.threads = []

    def get(self, at):
        return U32.unpack_from(self.mem, at)[0]

    def put(self, at, n):
        U32.pack_into(self.mem, at, n & 0xFFFFFFFF)

    def start(self):
        self.put(self.rx + 8, 1)
        for method in (self.send, self.receive):
            t = threading.Thread(target=self.worker, args=(method,), daemon=True)
            t.start()
            self.threads.append(t)

    def worker(self, method):
        try:
            method()
        except Exception as exc:
            if not self.stop.is_set():
                self.error = exc
                self.stop.set()

    def send(self):
        sock = self.socket
        base = self.tx
        seq = 0
        last_ready = 1
        last_time = time.monotonic()
        while not self.stop.is_set():
            ready = self.get(base + 8) or 1
            if ready != last_ready or time.monotonic() - last_time >= 4:
                data = struct.pack("<QHB", seq, 1, ready)
                sock.sendall(data + hmac.digest(self.keys[0], data, "sha256"))
                seq += 1
                last_ready = ready
                last_time = time.monotonic()
            h = self.get(base + 4)
            if h == self.get(base):
                self.stop.wait(0.001)
                continue
            start = base + 16 + h % COUNT * SLOT
            n = self.get(start)
            if not 80 <= n <= SLOT:
                raise ValueError("Local queue error.")
            packet = self.mem[start : start + n]
            validate(packet)
            data = struct.pack("<QH", seq, n) + packet
            sock.sendall(data + hmac.digest(self.keys[0], data, "sha256"))
            self.put(base + 4, h + 1)
            seq += 1

    def receive(self):
        sock = self.socket
        base = self.rx
        seq = 0
        while not self.stop.is_set():
            header = exact(sock, 10)
            count, n = struct.unpack("<QH", header)
            if count != seq or not (n == 1 or 80 <= n <= SLOT):
                raise ValueError("Invalid packet sequence or length.")
            packet = exact(sock, n)
            mac = hmac.digest(self.keys[1], header + packet, "sha256")
            if not hmac.compare_digest(exact(sock, 32), mac):
                raise ValueError("Invalid Link Play packet signature.")
            if n == 1:
                if not (1 <= packet[0] <= 5 or 12 <= packet[0] <= 31):
                    raise ValueError("Invalid pause state.")
                self.put(base + 8, packet[0])
                seq += 1
                continue
            validate(packet)
            t = self.get(base)
            while ((t - self.get(base + 4)) & 0xFFFFFFFF) >= COUNT:
                if self.stop.wait(0.002):
                    return
            start = base + 16 + t % COUNT * SLOT
            self.mem[start : start + n] = packet
            self.put(base, t + 1)
            self.put(base + 12, U32.unpack_from(packet, 8)[0])
            seq += 1

    def close(self):
        self.stop.set()
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.socket.close()
        for thread in self.threads:
            thread.join()
        self.put(self.rx + 8, 0)
