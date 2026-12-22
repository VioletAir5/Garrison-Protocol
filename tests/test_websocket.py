"""Run against a local room_service, including one started in a debugger."""

import json
import socket
import unittest
from http.client import HTTPConnection

from websockets.exceptions import ConnectionClosed
from websockets.sync.client import connect

URL = "ws://127.0.0.1:8080/ws"


def session():
    return connect(URL, open_timeout=5, close_timeout=3, compression=None)


def ping(c, **extra):
    return json.dumps({"t": "ping", "c": c, **extra}, ensure_ascii=False)


class WebSocketTests(unittest.TestCase):
    def check_pong(self, ws, c, rid=None):
        msg = json.loads(ws.recv(timeout=5))
        self.assertIsInstance(msg.pop("s"), int)
        expected = {"t": "pong", "c": c}
        if rid is not None:
            expected["rid"] = rid
        self.assertEqual(msg, expected)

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

    def test_bad_message_then_ping(self):
        with session() as ws:
            for text, rid in [
                ("", None), ("{", None), ("[]", None),
                ('{"t":"ping","c":1,"c":2}', None),
                ('{"t":"ping","rid":0}', 0),
                ('{"t":"ping","rid":"1","c":1}', None),
                ('{"t":"unknown","rid":42}', 42),
                ('{"t":"hello","name":"甲","token":"private","rid":7}', 7),
            ]:
                ws.send(text)
                raw = ws.recv(timeout=5)
                self.assertNotIn("private", raw)
                msg = json.loads(raw)
                self.assertEqual((msg["t"], msg["code"]), ("error", "BAD_MSG"))
                if rid is None:
                    self.assertNotIn("rid", msg)
                else:
                    self.assertEqual(msg["rid"], rid)
            ws.send(ping(5, rid=0))
            self.check_pong(ws, 5, 0)

    def test_routing_guards_and_recovery(self):
        with session() as ws, session() as other:
            # A client-supplied identity cannot unlock protected handlers.
            for frame, reason in [
                ({"t": "room.join", "code": "A!23"}, "invalid message"),
                ({"t": "room.join", "code": "A123", "playerId": "forged"}, "hello required"),
                ({"t": "state.resync"}, "hello required"),
            ]:
                ws.send(json.dumps({**frame, "rid": 0}))
                other.send(ping(42, rid=0))
                self.assertEqual(json.loads(ws.recv(timeout=5)), {
                    "t": "error", "code": "BAD_MSG", "msg": reason, "rid": 0
                })
                self.check_pong(other, 42, 0)
            ws.send(ping(3))
            self.check_pong(ws, 3)

    def request(self, ws, kind="hello", **fields):
        ws.send(json.dumps({"t": kind, **fields}))
        reply = json.loads(ws.recv(timeout=5))
        self.assertEqual(reply.get("rid"), fields.get("rid"))
        return reply

    def test_hello_and_identity_isolation(self):
        with session() as a, session() as b:
            first = self.request(a, name="甲", rid=0, playerId="forged",
                                 gp={"caps": ["cmd.v1", "future.v1"]})
            self.assertEqual(first["t"], "welcome")
            self.assertFalse(first["resumed"])
            self.assertEqual(first["name"], "甲")
            self.assertEqual(first["version"], 1)
            self.assertEqual(first["gp"]["caps"], [])
            self.assertIsInstance(first["serverNow"], int)
            self.assertNotEqual(first["playerId"], "forged")
            self.assertRegex(first["token"], r"^[0-9a-f]{64}$")
            self.assertEqual(self.request(a, name="乙")["msg"], "already authenticated")
            self.assertEqual(self.request(b, "state.resync")["msg"], "hello required")
            second = self.request(b, name="甲")
            self.assertNotEqual(first["playerId"], second["playerId"])
            self.assertNotEqual(first["token"], second["token"])
            # Auth passed. No room handler is installed yet.
            self.assertEqual(self.request(a, "state.resync")["msg"], "unsupported request")

    def test_resume_after_disconnect(self):
        with session() as a:
            first = self.request(a, name="甲")
        with session() as b:
            restored = self.request(b, name="乙", token=first["token"], noReplace=True, rid=4)
            self.assertEqual(restored["t"], "welcome")
            self.assertTrue(restored["resumed"])
            self.assertEqual(restored["playerId"], first["playerId"])
            self.assertEqual(restored["name"], "甲")

    def test_takeover_and_late_close(self):
        with session() as a, session() as b:
            first = self.request(a, name="甲")
            token = first["token"]
            for options in [{"noReplace": True}, {"gp": {"roomId": "wrong"}}, {"claimAt": 1}]:
                result = self.request(b, name="乙", token=token, **options)
                self.assertEqual(result["t"], "error")
                self.assertNotIn(token, json.dumps(result))
                self.assertEqual(self.request(b, "state.resync")["msg"], "hello required")
                self.assertEqual(self.request(a, "state.resync")["msg"], "unsupported request")
            restored = self.request(b, name="乙", token=token)
            self.assertTrue(restored["resumed"])
            self.assertEqual(restored["playerId"], first["playerId"])
            self.assertEqual(self.request(a, "room.join", code="A123")["msg"], "session replaced")
            self.assertEqual(self.request(a, name="甲", token=token)["msg"], "already authenticated")
            a.close()
            self.assertEqual(self.request(b, "state.resync")["msg"], "unsupported request")
            with session() as c:
                self.assertEqual(self.request(c, name="丙", token=token, noReplace=True)["msg"],
                                 "resume rejected")

    def test_text_and_fragments(self):
        with session() as ws:
            self.assertEqual(ws.response.status_code, 101)
            text = ping(1.5, extra="你好，RoomService 👋")
            ws.send([text[:2], text[2:12], text[12:]])
            self.check_pong(ws, 1.5)
        self.assertEqual(ws.close_code, 1000)

    def test_two_clients_in_order(self):
        with session() as a, session() as b:
            for i in range(64):
                a.send(ping(i, rid=i))
                b.send(ping(i+100, rid=i))
            for i in range(64):
                self.check_pong(a, i, i)
                self.check_pong(b, i+100, i)

    def test_pending_limits_are_reusable(self):
        # More than 256 KiB of small pong replies on one connection.
        with session() as ws:
            for start in range(0, 6144, 64):
                for i in range(start, start + 64):
                    ws.send(ping(i, rid=i))
                for i in range(start, start + 64):
                    self.check_pong(ws, i, i)

    def test_message_size_boundary(self):
        with session() as ws:
            text = ping(1).ljust(16 * 1024)
            ws.send(text)
            self.check_pong(ws, 1)
            ws.send(text + " ")
            with self.assertRaises(ConnectionClosed):
                ws.recv(timeout=5)
            self.assertEqual(ws.close_code, 1009)

    def test_abrupt_disconnect_does_not_break_peer(self):
        with session() as active, session() as dropped:
            dropped.send(ping(1))
            dropped.socket.shutdown(socket.SHUT_RDWR)
            active.send(ping(2))
            self.check_pong(active, 2)

    def test_binary_rejected_then_reconnect(self):
        with session() as ws:
            ws.send(b"binary")
            with self.assertRaises(ConnectionClosed):
                ws.recv(timeout=5)
            self.assertEqual(ws.close_code, 1003)
        with session() as ws:
            ws.send(ping(3))
            self.check_pong(ws, 3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
