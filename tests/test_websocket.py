"""Run against a local room_service, including one started in a debugger."""

import json
import os
import socket
import unittest
from contextlib import ExitStack
from http.client import HTTPConnection

from websockets.exceptions import ConnectionClosed
from websockets.sync.client import connect

PORT = int(os.environ.get("GARRISON_PORT", "8080"))
URL = f"ws://127.0.0.1:{PORT}/ws"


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
                client = HTTPConnection("127.0.0.1", PORT, timeout=5)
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
            self.assertEqual(first["gp"]["caps"], ["cmd.v1"])
            self.assertIsInstance(first["serverNow"], int)
            self.assertNotEqual(first["playerId"], "forged")
            self.assertRegex(first["token"], r"^[0-9a-f]{64}$")
            self.assertEqual(self.request(a, name="乙")["msg"], "already authenticated")
            self.assertEqual(self.request(b, "state.resync")["msg"], "hello required")
            second = self.request(b, name="甲")
            self.assertNotEqual(first["playerId"], second["playerId"])
            self.assertNotEqual(first["token"], second["token"])
            self.assertEqual(self.request(a, "state.resync")["code"], "NOT_IN_ROOM")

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
                self.assertEqual(self.request(a, "state.resync")["code"], "NOT_IN_ROOM")
            restored = self.request(b, name="乙", token=token)
            self.assertTrue(restored["resumed"])
            self.assertEqual(restored["playerId"], first["playerId"])
            self.assertEqual(self.request(a, "room.join", code="A123")["msg"], "session replaced")
            self.assertEqual(self.request(a, name="甲", token=token)["msg"], "already authenticated")
            a.close()
            self.assertEqual(self.request(b, "state.resync")["code"], "NOT_IN_ROOM")
            with session() as c:
                self.assertEqual(self.request(c, name="丙", token=token, noReplace=True)["msg"],
                                 "resume rejected")

    def room_state(self, ws):
        state = json.loads(ws.recv(timeout=5))
        self.assertEqual(state["t"], "room.state")
        self.assertEqual(set(state), {"t", "code", "mode", "seats", "spectatorCount"})
        self.assertRegex(state["code"], r"^[A-Z0-9]{4}$")
        self.assertEqual(state["mode"], "coop")
        for seat, entry in enumerate(state["seats"]):
            if entry is not None:
                self.assertEqual(entry["seat"], seat)
                self.assertEqual(set(entry), {"playerId", "seat", "connected", "name"})
        return state

    def room_ok(self, ws, kind, **fields):
        self.assertEqual(self.request(ws, kind, rid=0, **fields), {"t": "ok", "rid": 0})
        return self.room_state(ws)

    def test_room_membership(self):
        with ExitStack() as stack:
            def login(name):
                ws = stack.enter_context(session())
                return ws, self.request(ws, name=name)["playerId"]

            host, host_id = login("host")
            state = self.room_ok(host, "room.create", mode="coop", playerId="fake")
            code = state["code"]
            seats = state["seats"]
            self.assertIn(len(seats), (2, 4))
            self.assertEqual(seats[0]["playerId"], host_id)
            self.assertEqual(seats[1:], [None] * (len(seats) - 1))
            self.assertEqual(self.request(host, "room.create", mode="coop")["code"],
                             "ALREADY_IN_ROOM")
            others = []
            for i in range(1, len(seats)):
                peer, pid = login("peer" + str(i))
                joined = self.room_ok(peer, "room.join", code=code.lower(), playerId=host_id)
                self.assertEqual(joined["seats"][i]["playerId"], pid)
                for member in [host, *others]:
                    self.assertEqual(self.room_state(member), joined)
                others.append(peer)

            viewer, vid = login("viewer")
            self.assertEqual(self.request(viewer, "room.join", code=code)["code"], "ROOM_FULL")
            watched = self.room_ok(viewer, "room.spectate", code=code)
            self.assertEqual(watched["spectatorCount"], 1)
            self.assertNotIn(vid, json.dumps(watched))
            for member in [host, *others]:
                self.assertEqual(self.room_state(member), watched)
            self.assertEqual(self.room_ok(host, "state.resync"), watched)

            outsider, _ = login("outsider")
            another = self.room_ok(outsider, "room.create", mode="coop")
            self.assertNotEqual(another["code"], code)
            self.assertNotIn(host_id, json.dumps(another))
            self.assertEqual(self.request(viewer, "room.join", code=another["code"])["code"],
                             "ALREADY_IN_ROOM")
            self.assertEqual(self.request(host, "room.leave", rid=9), {"t": "ok", "rid": 9})
            self.assertEqual(self.request(host, "room.leave")["code"], "NOT_IN_ROOM")
            watched["seats"][0] = None
            for member in [*others, viewer]:
                self.assertEqual(self.room_state(member), watched)
            for i, peer in enumerate(others, 1):
                self.assertEqual(self.request(peer, "room.leave", rid=1)["t"], "ok")
                watched["seats"][i] = None
                for member in [*others[i:], viewer]:
                    self.assertEqual(self.room_state(member), watched)
            for member in [host, *others]:
                member.send(ping(99))
                self.check_pong(member, 99)
            self.assertEqual(self.room_ok(viewer, "state.resync")["seats"], [None] * len(seats))
            self.assertEqual(self.request(viewer, "room.leave", rid=2)["t"], "ok")
            self.assertEqual(self.request(host, "room.join", code=code)["code"], "ROOM_NOT_FOUND")
            self.assertEqual(self.room_ok(outsider, "state.resync"), another)

    def test_room_resume_and_stale_connection(self):
        with session() as a, session() as b, session() as c:
            auth = self.request(a, name="Alice")
            original = self.room_ok(a, "room.create", mode="coop")
            self.request(c, name="Watcher")
            watched = self.room_ok(c, "room.spectate", code=original["code"])
            self.assertEqual(self.room_state(a), watched)
            welcome = self.request(b, name="new", token=auth["token"], rid=2)
            self.assertTrue(welcome["resumed"])
            self.assertEqual(self.room_state(b), watched)
            # A live takeover does not change public presence. The next
            # membership update must reach only the replacement.
            self.assertEqual(self.request(c, "room.leave", rid=10)["t"], "ok")
            self.assertEqual(self.room_state(b), original)
            self.assertEqual(self.room_ok(c, "room.spectate", code=original["code"]), watched)
            self.assertEqual(self.room_state(b), watched)
            self.assertEqual(self.request(a, "room.leave", rid=3)["msg"], "session replaced")
            a.close()
            self.assertTrue(self.room_ok(c, "state.resync")["seats"][0]["connected"])
            b.close()
            offline = self.room_state(c)
            self.assertFalse(offline["seats"][0]["connected"])
            self.assertEqual(offline["seats"][0]["playerId"], auth["playerId"])
            with session() as d:
                self.assertTrue(self.request(d, name="new", token=auth["token"])["resumed"])
                self.assertEqual(self.room_state(d), watched)
                self.assertEqual(self.room_state(c), watched)
                for member in (c, d):
                    member.send(ping(101))
                    self.check_pong(member, 101)

    def test_spectator_resume_is_private(self):
        with session() as host, session() as viewer, session() as replacement:
            self.request(host, name="host")
            code = self.room_ok(host, "room.create", mode="coop")["code"]
            auth = self.request(viewer, name="watcher")
            watched = self.room_ok(viewer, "room.spectate", code=code)
            self.assertEqual(self.room_state(host), watched)
            viewer.close()
            self.assertTrue(self.request(replacement, name="watcher",
                                         token=auth["token"])["resumed"])
            self.assertEqual(self.room_state(replacement), watched)
            # The retained spectator count never changed.
            host.send(ping(102))
            self.check_pong(host, 102)
            replacement.send(json.dumps({"t": "room.leave"}))
            self.assertEqual(self.room_state(host)["spectatorCount"], 0)
            replacement.send(ping(103))
            self.check_pong(replacement, 103)

    def view(self, ws, seq, stream=None, room_id=None):
        state = json.loads(ws.recv(timeout=5))
        self.assertEqual(state["t"], "room.state")
        self.assertEqual(set(state), {"t", "code", "mode", "seats", "spectatorCount", "gp"})
        gp = state["gp"]
        self.assertTrue(gp["roomId"] and gp["stream"])
        expected = {"roomId": room_id or gp["roomId"], "stream": stream or gp["stream"],
                    "seq": seq}
        if seq == 1:
            expected["snapshotEnd"] = True
        self.assertEqual(gp, expected)
        for seat in state["seats"]:
            if seat:
                self.assertEqual(set(seat), {"playerId", "name", "seat", "connected"})
        return state

    def test_independent_view_streams_and_legacy(self):
        with session() as a, session() as b, session() as c:
            caps = ["cmd.v1", "view.v1"]
            auth = self.request(a, name="host", gp={"caps": caps + ["view.v1", "counter.v1"]})
            self.assertEqual(auth["gp"]["caps"], caps)
            create = dict(mode="coop", gp={"commandId": "create"})
            ack = self.request(a, "room.create", rid=1, **create)
            rid = ack["gp"]["roomId"]
            initial = self.view(a, 1, room_id=rid)
            sa = initial["gp"]["stream"]
            code = initial["code"]
            self.assertEqual(self.request(a, "room.create", rid=2, **create), {**ack, "rid": 2})

            # view.v1 alone does not require command IDs.
            self.assertEqual(self.request(b, name="bob", gp={"caps": ["view.v1"]})["gp"]["caps"],
                             ["view.v1"])
            self.assertEqual(self.request(b, "room.join", code=code, rid=3), {"t": "ok", "rid": 3})
            sb = self.view(b, 1, room_id=rid)["gp"]["stream"]
            self.assertNotEqual(sa, sb)
            self.view(a, 2, sa, rid)

            self.request(c, name="legacy")
            old = self.room_ok(c, "room.spectate", code=code)
            for ws, seq, stream in [(a, 3, sa), (b, 2, sb)]:
                pushed = self.view(ws, seq, stream, rid)
                del pushed["gp"]
                self.assertEqual(pushed, old)
            self.assertEqual(self.request(a, "state.resync", rid=4)["t"], "ok")
            fresh = self.view(a, 1, room_id=rid)["gp"]["stream"]
            self.assertNotEqual(fresh, sa)
            self.request(c, "room.leave", rid=5)
            self.view(a, 2, fresh, rid)
            self.view(b, 3, sb, rid)
            # Replaying the create after a resync must preserve the new stream.
            self.assertEqual(self.request(a, "room.create", rid=6, **create), {**ack, "rid": 6})
            self.request(b, "room.leave", rid=7)
            self.view(a, 3, fresh, rid)
            self.request(b, "room.spectate", code=code, rid=8)
            self.assertNotEqual(self.view(b, 1, room_id=rid)["gp"]["stream"], sb)
            self.view(a, 4, fresh, rid)

    def test_view_resume_and_late_close(self):
        with session() as old, session() as watch, session() as new, session() as last:
            caps = {"caps": ["view.v1"]}
            auth = self.request(old, name="p", gp=caps)
            self.request(old, "room.create", mode="coop", rid=1)
            initial = self.view(old, 1)
            code, gp = initial["code"], initial["gp"]
            self.request(watch, name="w", gp=caps)
            self.request(watch, "room.spectate", code=code, rid=2)
            watcher = self.view(watch, 1)["gp"]["stream"]
            self.view(old, 2, gp["stream"])
            resume = dict(name="p", token=auth["token"])
            denied = self.request(new, gp={**caps, "roomId": "r999999"}, **resume)
            self.assertEqual(denied["t"], "error")
            self.assertEqual(self.request(old, "state.resync", rid=3)["t"], "ok")
            refreshed = self.view(old, 1)["gp"]["stream"]
            target = {**caps, "roomId": gp["roomId"]}
            self.assertTrue(self.request(new, gp=target, **resume)["resumed"])
            active = self.view(new, 1, room_id=gp["roomId"])["gp"]["stream"]
            self.assertNotIn(active, [gp["stream"], refreshed])
            old.close()
            self.request(watch, "room.leave", rid=4)
            self.view(new, 2, active)
            self.request(watch, "room.spectate", code=code, rid=5)
            current = self.view(watch, 1)["gp"]["stream"]
            self.assertNotEqual(current, watcher)
            self.view(new, 3, active)
            new.close()
            self.assertFalse(self.view(watch, 2, current)["seats"][0]["connected"])
            self.assertTrue(self.request(last, gp=target, **resume)["resumed"])
            self.assertNotEqual(self.view(last, 1)["gp"]["stream"], active)
            self.assertTrue(self.view(watch, 3, current)["seats"][0]["connected"])

    def test_snapshot_and_join_race(self):
        # Whichever socket the IO thread serves first, the join must
        # appear exactly once on this side of the snapshot boundary.
        with session() as a, session() as b:
            self.request(a, name="a", gp={"caps": ["view.v1"]})
            self.request(a, "room.create", mode="coop", rid=1)
            initial = self.view(a, 1)
            stream = initial["gp"]["stream"]
            self.request(b, name="b")
            for _ in range(6):
                b.send(json.dumps(dict(t="room.spectate", code=initial["code"], rid=2)))
                a.send(json.dumps(dict(t="state.resync", rid=3)))
                self.assertEqual(json.loads(b.recv(timeout=5)), {"t": "ok", "rid": 2})
                self.room_state(b)
                first = json.loads(a.recv(timeout=5))
                before = first["t"] == "room.state"
                if before:
                    self.assertEqual(first["gp"]["stream"], stream)
                    self.assertEqual(first["spectatorCount"], 1)
                    first = json.loads(a.recv(timeout=5))
                self.assertEqual(first["rid"], 3)
                snap = self.view(a, 1)
                self.assertNotEqual(snap["gp"]["stream"], stream)
                stream = snap["gp"]["stream"]
                self.assertEqual(snap["spectatorCount"], int(before))
                if not before:
                    self.assertEqual(self.view(a, 2, stream)["spectatorCount"], 1)
                self.request(b, "room.leave", rid=4)
                self.assertEqual(self.view(a, 2 if before else 3, stream)["spectatorCount"], 0)

    def test_command_replay_and_takeover(self):
        caps = {"caps": ["cmd.v1", "cmd.v1", "chat.v1"]}
        with session() as a, session() as b, session() as replacement:
            identity = self.request(a, name="host", gp=caps)
            self.assertEqual(identity["gp"]["caps"], ["cmd.v1"])
            self.assertEqual(self.request(a, "room.create", mode="coop", rid=1)["code"],
                             "BAD_MSG")
            gp = {"commandId": "same"}
            self.assertEqual(self.request(a, "room.create", mode="coop", gp=gp)["code"],
                             "BAD_MSG")
            first = self.request(a, "room.create", mode="coop", gp=gp, rid=0)
            state = self.room_state(a)
            room_id = first["gp"]["roomId"]
            self.assertEqual(first, {"t": "ok", "rid": 0, "gp": {**gp, "roomId": room_id}})
            self.assertEqual(self.request(a, "room.create", mode="coop", gp=gp, rid=2,
                                          playerId="forged"), {**first, "rid": 2})

            # Shared command IDs across identities are independent.
            self.request(b, name="guest", gp=caps)
            joined = self.request(b, "room.join", code=state["code"].lower(), gp=gp, rid=3)
            self.assertEqual(joined, {**first, "rid": 3})
            shared = self.room_state(b)
            self.assertEqual(self.room_state(a), shared)
            conflict = self.request(b, "room.spectate", code=state["code"], gp=gp, rid=4)
            self.assertEqual(conflict["gp"]["reason"], "COMMAND_CONFLICT")
            self.assertEqual(self.request(b, "room.join", code=state["code"], rid=5, gp=gp),
                             {**joined, "rid": 5})

            # The old socket cannot read a receipt after live takeover.
            restore = self.request(replacement, name="host", gp=caps, token=identity["token"])
            self.assertTrue(restore["resumed"])
            self.assertEqual(self.room_state(replacement), shared)
            stale = self.request(a, "room.create", mode="coop", rid=6, gp=gp)
            self.assertEqual(stale["msg"], "session replaced")
            self.assertEqual(self.request(replacement, "room.create", mode="coop", rid=7, gp=gp),
                             {**first, "rid": 7})
            for ws in (b, replacement):
                ws.send(ping(12))
                self.check_pong(ws, 12)

    def test_command_leave_and_failed_receipts(self):
        with session() as host, session() as watcher:
            self.request(host, name="host")
            state = self.room_ok(host, "room.create", mode="coop")
            self.request(watcher, name="watcher", gp={"caps": ["cmd.v1"]})
            watch = {"code": state["code"], "gp": {"commandId": "watch"}}
            # Simulate losing the first reply by pipelining a retry.
            for rid in (1, 2):
                watcher.send(json.dumps({"t": "room.spectate", "rid": rid, **watch}))
            ack = json.loads(watcher.recv(timeout=5))
            self.assertEqual(ack["rid"], 1)
            shared = self.room_state(watcher)
            self.assertEqual(json.loads(watcher.recv(timeout=5)), {**ack, "rid": 2})
            self.assertEqual(self.room_state(host), shared)
            room_id = ack["gp"]["roomId"]
            self.assertEqual(self.request(watcher, "state.resync", rid=3)["gp"]["roomId"],
                             room_id)
            self.assertEqual(self.room_state(watcher), shared)
            wrong = {"commandId": "leave", "roomId": "wrong"}
            denied = self.request(watcher, "room.leave", gp=wrong, rid=4)
            self.assertEqual(denied["code"], "ROOM_NOT_FOUND")
            changed = self.request(watcher, "room.leave", gp={**wrong, "roomId": room_id}, rid=5)
            self.assertEqual(changed["gp"]["reason"], "COMMAND_CONFLICT")
            gp = {"commandId": "exit", "roomId": room_id}
            left = self.request(watcher, "room.leave", gp=gp, rid=6)
            self.assertEqual(left["t"], "ok")
            self.assertEqual(self.room_state(host), state)
            self.assertEqual(self.request(watcher, "room.leave", gp=wrong, rid=7),
                             {**denied, "rid": 7})
            new = self.request(watcher, "room.create", mode="coop", rid=8,
                               gp={"commandId": "new"})
            self.assertNotEqual(new["gp"]["roomId"], room_id)
            other = self.room_state(watcher)
            self.assertEqual(self.request(watcher, "room.leave", gp=gp, rid=9),
                             {**left, "rid": 9})
            self.assertEqual(self.request(watcher, "room.leave", rid=10,
                                          gp={**gp, "commandId": "old"})["code"],
                             "ROOM_NOT_FOUND")
            self.assertEqual(self.request(watcher, "state.resync", rid=11)["t"], "ok")
            self.assertEqual(self.room_state(watcher), other)
            host.send(ping(13))
            self.check_pong(host, 13)

    def test_room_no_rid_and_unsupported_extensions(self):
        with session() as ws:
            self.request(ws, name="test")
            denied = self.request(ws, "room.create", mode="coop", rid=4,
                                  gp={"commandId": "create-1"})
            self.assertEqual(denied["code"], "BAD_MSG")
            ws.send(json.dumps({"t": "room.create", "mode": "coop"}))
            initial = self.room_state(ws)
            denied = self.request(ws, "room.leave", rid=5,
                                  gp={"commandId": "leave-1", "roomId": "wrong"})
            self.assertEqual(denied["code"], "BAD_MSG")
            self.assertEqual(self.room_ok(ws, "state.resync"), initial)
            ws.send(json.dumps({"t": "room.leave"}))
            ws.send(ping(12))
            self.check_pong(ws, 12)
            self.assertEqual(self.request(ws, "state.resync", rid=6)["code"], "NOT_IN_ROOM")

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
