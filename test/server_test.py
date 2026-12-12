"""Run in the repository root against a fresh, disposable Linux server."""
import signal
import socket
import subprocess
import sys
from contextlib import closing
from pathlib import Path
from threading import Thread

from integration import frame, receive, snapshot


def main():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        address = probe.getsockname()

    with subprocess.Popen(["./server", str(address[1])], stdout=subprocess.PIPE,
                          text=True) as server, closing(server.stdout):
        try:
            assert server.stdout.readline().startswith("listening ")
            log = []
            reader = Thread(target=log.extend, args=(server.stdout,), daemon=True)
            reader.start()
            with socket.create_connection(address, 5) as a, socket.create_connection(address, 5) as b:
                assert snapshot(a) == snapshot(b) == bytes(10000)
                a.sendall(frame(1, bytes([99, 1, 7])))
                assert receive(a) == (3, 0, b"", True)
                assert snapshot(b)[199] == 7
                children = Path(f"/proc/{server.pid}/task/{server.pid}/children")
                pids = children.read_text().split()
                assert len(pids) == 2
                print("PASS shared canvas across child PIDs", *pids, flush=True)

                subprocess.run([sys.executable, "test/integration.py", "--server",
                                address[0], str(address[1])], check=True, timeout=90)
                assert snapshot(b)[199] == (99 + 1) % 8
                a.sendall(frame(2)[:3])
                server.send_signal(signal.SIGINT)
                assert server.wait(timeout=8) == 0
                assert all(not Path(f"/proc/{pid}").exists() for pid in pids)
                reader.join(timeout=2)
                assert "shutdown complete\n" in log
                print("PASS SIGINT with idle and partial-frame clients, children reaped")
        finally:
            if server.poll() is None:
                server.terminate()
                try:
                    server.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    server.kill()


if __name__ == "__main__":
    main()
