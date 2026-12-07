import base64
import hashlib
from pathlib import Path
import queue
import select
import socket
import subprocess
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"


def exact(sock, length):
    result = bytearray()
    while len(result) < length:
        part = sock.recv(length - len(result))
        if not part:
            raise EOFError("WebSocket disconnected")
        result.extend(part)
    return bytes(result)


def frame(payload, opcode=1, final=True):
    if isinstance(payload, str):
        payload = payload.encode("ascii")
    assert len(payload) < 126
    return bytes([(0x80 if final else 0) | opcode, len(payload)]) + payload


class TciIntegration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        BUILD.mkdir(exist_ok=True)
        cls.executable = BUILD / "test-tci"
        subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Isrc", str(ROOT / "src" / "tci.c"), str(ROOT / "src" / "vfo.c"), str(ROOT / "src" / "ui.c"),
                        str(ROOT / "tests" / "tci_driver.c"), "-o", str(cls.executable),
                        "-ldl", "-lm"], cwd=ROOT, check=True)

    def setUp(self):
        self.server = socket.socket()
        self.server.bind(("127.0.0.1", 0))
        self.server.listen(2)
        self.server.settimeout(8)
        self.client = subprocess.Popen([str(self.executable), str(self.server.getsockname()[1])],
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE, text=True, bufsize=1)
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=lambda: [self.lines.put(line.strip()) for line in self.client.stdout],
                                       daemon=True)
        self.reader.start()
        self.connections = []

    def tearDown(self):
        for connection in self.connections:
            connection.close()
        self.server.close()
        self.client.stdin.close()
        try:
            self.client.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.client.kill()
            self.client.wait()
        error = self.client.stderr.read()
        self.client.stdout.close()
        self.client.stderr.close()
        if self.client.returncode != 0:
            self.fail(f"TCI client exited {self.client.returncode}: {error}")

    def state(self, expected, timeout=5):
        end = time.monotonic() + timeout
        seen = []
        while time.monotonic() < end:
            try:
                line = self.lines.get(timeout=max(0.01, end - time.monotonic()))
            except queue.Empty:
                break
            seen.append(line)
            if expected(line):
                return line
        self.fail(f"Expected client state; observed: {seen}")

    def set_frequency(self, value):
        self.client.stdin.write(f"SET {value}\n")
        self.client.stdin.flush()
        self.state(lambda line: int(line.split()[1]) == value)

    def accept(self, valid=True, suffix=b""):
        conn, _ = self.server.accept()
        self.connections.append(conn)
        conn.settimeout(5)
        data = bytearray()
        while b"\r\n\r\n" not in data:
            data.extend(conn.recv(4096))
        headers = data.decode("ascii").split("\r\n")
        key = next(line.split(":", 1)[1].strip() for line in headers if line.lower().startswith("sec-websocket-key:"))
        digest = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        response = ("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                    "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: "
                    + (digest if valid else "invalid") + "\r\n\r\n").encode()
        conn.sendall(response[:17])
        time.sleep(0.03)
        conn.sendall(response[17:] + suffix)
        return conn

    def receive(self, conn, wanted, timeout=5):
        end = time.monotonic() + timeout
        seen = []
        while time.monotonic() < end:
            conn.settimeout(max(0.01, end - time.monotonic()))
            try:
                header = exact(conn, 2)
                self.assertTrue(header[1] & 0x80, "client frames must be masked")
                length = header[1] & 127
                self.assertLess(length, 126)
                mask = exact(conn, 4)
                body = exact(conn, length)
                body = bytes(value ^ mask[i % 4] for i, value in enumerate(body))
                opcode = header[0] & 15
                if opcode == 9:
                    conn.sendall(frame(body, 10))
                seen.append((opcode, body))
                if wanted(opcode, body):
                    return body
            except socket.timeout:
                break
        self.fail(f"Expected WebSocket frame; observed {seen}")

    def test_frequency_meter_reconnect_and_fragmentation(self):
        self.set_frequency(8888000)
        conn = self.accept(suffix=frame("vfo:0,0,710", final=False) +
                           frame(b"check", opcode=9) + frame("0000;rx_smeter:0,0,-103.5;", opcode=0))
        self.state(lambda line: line == "ONLINE 7100000 1 -103.5")
        self.receive(conn, lambda op, body: op == 1 and body == b"vfo:0,0;")
        self.receive(conn, lambda op, body: op == 10 and body == b"check")
        self.set_frequency(7101000)
        self.receive(conn, lambda op, body: op == 1 and body == b"vfo:0,0,7101000;")
        self.set_frequency(7102000)
        self.receive(conn, lambda op, body: op == 1 and body == b"vfo:0,0,7102000;")
        conn.sendall(frame("vfo:1,0,9000000;vfo:0,0,7101000;"))
        self.receive(conn, lambda op, body: op == 1 and body == b"vfo:0,0;")
        conn.sendall(frame("vfo:0,0,7102000;"))
        self.state(lambda line: line.startswith("ONLINE 7102000"))
        conn.sendall(frame("vfo:0,0,14074000;"))
        self.state(lambda line: line.startswith("ONLINE 14074000"))
        self.state(lambda line: line.startswith("ONLINE 14074000 0"), timeout=5)
        conn.close()
        self.state(lambda line: line.startswith("OFFLINE"))
        self.set_frequency(8000000)
        reconnect = self.accept(suffix=frame("vfo:0,0,7150000;"))
        self.state(lambda line: line.startswith("ONLINE 7150000"))
        self.receive(reconnect, lambda op, body: op == 1 and body == b"vfo:0,0;")
        end = time.monotonic() + 1.5
        while time.monotonic() < end:
            if not select.select([reconnect], [], [], end - time.monotonic())[0]:
                break
            body = self.receive(reconnect, lambda op, body: op == 1, timeout=2)
            self.assertNotEqual(body, b"vfo:0,0,8000000;")

    def test_rejects_bad_handshake_and_masked_server_frame(self):
        conn = self.accept(valid=False)
        self.state(lambda line: line.startswith("OFFLINE"))
        conn.close()
        conn = self.accept(suffix=bytes([0x81, 0x80, 0, 0, 0, 0]))
        self.state(lambda line: line.startswith("OFFLINE"), timeout=5)

    def test_intermediate_steps_sent_before_confirmation(self):
        conn = self.accept(suffix=frame("vfo:0,0,7100000;"))
        self.state(lambda line: line.startswith("ONLINE 7100000"))
        self.receive(conn, lambda op, body: body == b"vfo:0,0;")
        self.set_frequency(7103000)
        for hz in (7101000, 7102000, 7103000):
            self.receive(conn, lambda op, body: body == f"vfo:0,0,{hz};".encode(), timeout=1)
        self.set_frequency(7101000)
        for hz in (7102000, 7101000):
            self.receive(conn, lambda op, body: body == f"vfo:0,0,{hz};".encode(), timeout=1)
        conn.sendall(frame("vfo:0,0,7103000;"))
        self.receive(conn, lambda op, body: body == b"vfo:0,0;", timeout=1)
        conn.sendall(frame("vfo:0,0,7101000;"))
        self.state(lambda line: line.startswith("ONLINE 7101000"))
        conn.sendall(frame("vfo:0,0,14074000;"))
        self.state(lambda line: line.startswith("ONLINE 14074000"))

    def test_multiple_changes_in_one_input_batch(self):
        conn = self.accept(suffix=frame("vfo:0,0,7100000;"))
        self.state(lambda line: line.startswith("ONLINE 7100000"))
        self.receive(conn, lambda op, body: body == b"vfo:0,0;")
        self.client.stdin.write("SET 7101000\nSET 7102000\nSET 7101000\n")
        self.client.stdin.flush()
        for hz in (7101000, 7102000, 7101000):
            self.receive(conn, lambda op, body: body == f"vfo:0,0,{hz};".encode(), timeout=1)

    def test_rx_sensors_changes_only_and_receiver_filter(self):
        conn = self.accept(suffix=frame("vfo:0,0,7100000;rx_sensors:0,-103.5;"))
        self.state(lambda line: line == "ONLINE 7100000 1 -103.5")
        self.receive(conn, lambda op, body: body == b"rx_sensors_enable:true,30;")
        time.sleep(4)
        conn.sendall(frame("rx_sensors:1,-10;rx_sensors:0,nan;rx_sensors:0,-10,5;"
                           "rx_smeter:0,0,-20;vfo:0,0,7100000;"))
        self.state(lambda line: line == "ONLINE 7100000 1 -103.5")
        conn.sendall(frame("rx_sensors:0,-75.5;"))
        self.state(lambda line: line == "ONLINE 7100000 1 -75.5")
        conn.close()
        self.state(lambda line: line.startswith("OFFLINE 7100000 0"))

    def test_unconfirmed_write_reconnects_without_replay(self):
        conn = self.accept(suffix=frame("vfo:0,0,7100000;"))
        self.state(lambda line: line.startswith("ONLINE 7100000"))
        self.receive(conn, lambda op, body: body == b"vfo:0,0;")
        conn.sendall(frame("vfo:0,0,999999999;rx_smeter:0,0,nan;"))
        self.set_frequency(7101000)
        self.receive(conn, lambda op, body: body == b"vfo:0,0,7101000;")
        self.set_frequency(7102000)
        self.state(lambda line: line.startswith("OFFLINE 7102000"), timeout=7)
        conn.close()
        reconnect = self.accept(suffix=frame("vfo:0,0,7100500;"))
        self.state(lambda line: line.startswith("ONLINE 7100500"))
        self.receive(reconnect, lambda op, body: body == b"vfo:0,0;")
        end = time.monotonic() + 1.5
        while time.monotonic() < end:
            if not select.select([reconnect], [], [], end - time.monotonic())[0]:
                break
            body = self.receive(reconnect, lambda op, body: op == 1, timeout=2)
            self.assertNotEqual(body, b"vfo:0,0,7102000;")


if __name__ == "__main__":
    unittest.main()
