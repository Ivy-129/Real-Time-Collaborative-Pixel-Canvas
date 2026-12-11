"""Independent wire-format peer and acceptance probes. Uses only Python stdlib."""
import argparse
import contextlib
import socket
import socketserver
import struct
import subprocess
import threading
import time
import zlib

SIDE = 100


def frame(op, body=b"", status=0):
    prefix = struct.pack("!HBBI", 0x5043, op, status, len(body))
    return prefix + struct.pack("!I", zlib.crc32(prefix + body)) + body


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError
        data.extend(part)
    return bytes(data)


def receive(sock):
    header = read_exact(sock, 12)
    magic, op, status, length, crc = struct.unpack("!HBBII", header)
    if magic != 0x5043 or length > SIDE**2:
        raise ValueError("invalid header")
    body = read_exact(sock, length)
    return op, status, body, crc == zlib.crc32(header[:8] + body)


class TestPeer(socketserver.BaseRequestHandler):
    def handle(self):
        sock = self.request
        while True:
            try:
                op, status, body, valid = receive(sock)
                with self.server.lock:
                    if not valid:
                        reply = frame(4, status=1)
                    elif (op == 1 and status == 0 and len(body) == 3
                          and max(body[:2]) < SIDE and body[2] < 8):
                        x, y, color = body
                        self.server.canvas[y * SIDE + x] = color
                        reply = frame(3)
                    elif op == 2 and status == 0 and not body:
                        reply = frame(3, bytes(self.server.canvas))
                    else:
                        reply = frame(4, status=2)
                sock.sendall(reply)
            except (EOFError, OSError, ValueError):
                return


class Fixture(socketserver.ThreadingTCPServer):
    request_queue_size = 128
    daemon_threads = True


def snapshot(sock):
    sock.sendall(frame(2))
    op, status, body, valid = receive(sock)
    assert (op, status, valid, len(body)) == (3, 0, True, SIDE**2)
    return body


def probes(address):
    with socket.create_connection(address, timeout=3) as sock:
        original = snapshot(sock)
        # Pick a visibly different value even when repeating on the same board.
        color = (original[0] + 1) % 8
        write = frame(1, bytes([0, 0, color]))
        sock.sendall(write[:3])
        time.sleep(0.02)
        sock.sendall(write[3:] + frame(2))
        assert receive(sock) == (3, 0, b"", True)
        op, status, body, valid = receive(sock)
        expected = bytes([color]) + original[1:]
        assert (op, status, body, valid) == (3, 0, expected, True)
        damaged = bytearray(frame(1, bytes([0, 0, original[0]])))
        damaged[8] ^= 1
        for invalid, code in [(damaged, 1), (frame(1, bytes([100, 0, 3])), 2)]:
            sock.sendall(invalid)
            assert receive(sock) == (4, code, b"", True)
            assert snapshot(sock) == expected
    with socket.create_connection(address, timeout=3) as sock:
        assert snapshot(sock) == expected
    print("PASS split header, adjacent frames, single-pixel readback, CRC and bounds rejection")
    print("PASS disconnected, reconnected, retrieved matching full canvas", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", nargs=2, metavar=("IPv4", "PORT"),
                        help="test a dedicated running server; overwrites its canvas")
    args = parser.parse_args()
    with contextlib.ExitStack() as stack:
        if args.server:
            address = args.server[0], int(args.server[1])
        else:
            server = stack.enter_context(Fixture(("127.0.0.1", 0), TestPeer))
            server.canvas = bytearray(SIDE**2)
            server.lock = threading.Lock()
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            stack.callback(thread.join)
            stack.callback(server.shutdown)
            address = server.server_address
        print("Target:", "team server" if args.server else "independent loopback test fixture", flush=True)
        probes(address)
        subprocess.run(["./stress_test", address[0], str(address[1]), "100"], check=True)


if __name__ == "__main__":
    main()
