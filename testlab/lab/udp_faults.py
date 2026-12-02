"""Apply TestLab's seeded channel to UDP traffic from isolated loopback clients."""

from contextlib import ExitStack
from dataclasses import asdict, dataclass
import select
import socket
import threading
import time

from .netsim import Channel, ChannelConfig

LOOPBACK = "127.0.0.1"


@dataclass
class Datagram:
    sequence: int
    payload: bytes
    queued_ms: float
    forwarded: bool = False


class Direction:
    def __init__(self, seed: int, config: ChannelConfig):
        self.channel = Channel(seed, config)
        self.highest_forwarded = 0
        self.overtaken = 0
        self.duplicates_forwarded = 0
        self.min_delay_ms = None
        self.max_delay_ms = None

    def send(self, now_ms: float, payload: bytes) -> None:
        self.channel.send(now_ms, Datagram(self.channel.counters.sent + 1, payload, now_ms))

    def forward(self, now_ms: float, sock: socket.socket, destination: tuple[str, int]) -> None:
        for datagram in self.channel.advance(now_ms):
            sock.sendto(datagram.payload, destination)
            if datagram.forwarded:
                self.duplicates_forwarded += 1
                continue
            datagram.forwarded = True
            self.overtaken += int(datagram.sequence < self.highest_forwarded)
            self.highest_forwarded = max(self.highest_forwarded, datagram.sequence)
            delay = now_ms - datagram.queued_ms
            self.min_delay_ms = delay if self.min_delay_ms is None else min(delay, self.min_delay_ms)
            self.max_delay_ms = delay if self.max_delay_ms is None else max(delay, self.max_delay_ms)

    def summary(self) -> dict:
        return {
            **asdict(self.channel.counters),
            "in_flight": self.channel.in_flight(),
            "overtaken": self.overtaken,
            "duplicates_forwarded": self.duplicates_forwarded,
            "min_delay_ms": self.min_delay_ms,
            "max_delay_ms": self.max_delay_ms,
        }


class Link:
    def __init__(self, sock: socket.socket, seed: int, config: ChannelConfig):
        self.sock = sock
        self.port = sock.getsockname()[1]
        self.client = None
        self.up = Direction(seed, config)
        self.down = Direction(seed + 1, config)

    def receive(self, now_ms: float, server: tuple[str, int]) -> None:
        try:
            payload, address = self.sock.recvfrom(65535)
        except (BlockingIOError, ConnectionResetError):
            return

        if address == server:
            if self.client is not None:
                self.down.send(now_ms, payload)
        elif self.client is None or address == self.client:
            self.client = address
            self.up.send(now_ms, payload)


class LoopbackDatagrams:
    def __init__(self, server_port: int, link_count: int, seed: int, config: ChannelConfig):
        self.server = (LOOPBACK, server_port)
        self.link_count = link_count
        self.seed = seed
        self.config = config
        self.links = []
        self.stop = threading.Event()
        self.error = None
        self.resources = ExitStack()

    def __enter__(self):
        try:
            for index in range(self.link_count):
                sock = self.resources.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                sock.bind((LOOPBACK, 0))
                sock.setblocking(False)
                self.links.append(Link(sock, self.seed + 2 * index, self.config))
            self.thread = threading.Thread(target=self.run, name="testlab-udp-faults", daemon=True)
            self.thread.start()
        except BaseException:
            self.resources.close()
            raise
        return self

    def run(self) -> None:
        by_socket = {link.sock: link for link in self.links}
        sockets = list(by_socket)
        try:
            while not self.stop.is_set():
                readable, _, _ = select.select(sockets, [], [], 0.002)
                now_ms = time.perf_counter_ns() / 1_000_000
                for sock in readable:
                    by_socket[sock].receive(now_ms, self.server)
                for link in self.links:
                    if link.client is not None:
                        link.up.forward(now_ms, link.sock, self.server)
                        link.down.forward(now_ms, link.sock, link.client)
        except Exception as error:
            self.error = error

    def __exit__(self, exc_type, exc, tb):
        self.stop.set()
        self.thread.join(3)
        self.resources.close()
        if self.thread.is_alive():
            raise RuntimeError("UDP fault relay did not stop")
        if exc is None and self.error is not None:
            raise RuntimeError("UDP fault relay failed") from self.error

    def summary(self) -> dict:
        if self.thread.is_alive():
            raise RuntimeError("stop the UDP fault relay before reporting")
        return {
            "seed": self.seed,
            "clock": time.get_clock_info("perf_counter").implementation,
            "config": asdict(self.config),
            "links": [{"up": link.up.summary(), "down": link.down.summary()} for link in self.links],
        }
