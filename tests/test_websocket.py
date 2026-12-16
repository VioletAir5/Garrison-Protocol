"""Run against a local room_service, including one started in a debugger."""

import socket
import unittest
from http.client import HTTPConnection

from websockets.exceptions import ConnectionClosed
from websockets.sync.client import connect

URL = "ws://127.0.0.1:8080/ws"


def session():
    return connect(URL, open_timeout=5, close_timeout=3, compression=None)


class WebSocketTests(unittest.TestCase):
    def test_http_routes(self):
        for method, path, expected in [
            ("GET", "/health", 200),
            ("POST", "/health", 405),
            ("GET", "/ws", 404),
        ]:
            with self.subTest(method=method, path=path):
                client = HTTPConnection("127.0.0.1", 8080, timeout=5)
                try:
                    client.request(method, path)
                    response = client.getresponse()
                    self.assertEqual(response.status, expected)
                    if expected == 200:
                        self.assertEqual(response.read(), b'{"status":"ok"}')
                finally:
                    client.close()

    def test_text_and_fragments(self):
        with session() as ws:
            self.assertEqual(ws.response.status_code, 101)
            for text in ["", "你好，RoomService 👋", '{"type":"ready"}']:
                ws.send(text)
                self.assertEqual(ws.recv(timeout=5), text)
            ws.send(["one", "-", "message"])
            self.assertEqual(ws.recv(timeout=5), "one-message")
        self.assertEqual(ws.close_code, 1000)

    def test_two_clients_in_order(self):
        with session() as a, session() as b:
            for i in range(64):
                a.send(f"A{i}")
                b.send(f"B{i}")
            for i in range(64):
                self.assertEqual(a.recv(timeout=5), f"A{i}")
                self.assertEqual(b.recv(timeout=5), f"B{i}")

    def test_pending_limits_are_reusable(self):
        # Cross both lifetime totals without ever having more than one pending.
        with session() as ws:
            for i in range(256):
                text = f"{i}:" + "x" * 2048
                ws.send(text)
                self.assertEqual(ws.recv(timeout=5), text)

    def test_message_size_boundary(self):
        with session() as ws:
            text = "x" * (16 * 1024)
            ws.send(text)
            self.assertEqual(ws.recv(timeout=5), text)
            ws.send(text + "x")
            with self.assertRaises(ConnectionClosed):
                ws.recv(timeout=5)
            self.assertEqual(ws.close_code, 1009)

    def test_abrupt_disconnect_does_not_break_peer(self):
        with session() as active, session() as dropped:
            dropped.send("leaving without a close frame")
            dropped.socket.shutdown(socket.SHUT_RDWR)
            active.send("still here")
            self.assertEqual(active.recv(timeout=5), "still here")

    def test_binary_rejected_then_reconnect(self):
        with session() as ws:
            ws.send(b"binary")
            with self.assertRaises(ConnectionClosed):
                ws.recv(timeout=5)
            self.assertEqual(ws.close_code, 1003)
        with session() as ws:
            ws.send("back")
            self.assertEqual(ws.recv(timeout=5), "back")


if __name__ == "__main__":
    unittest.main(verbosity=2)
