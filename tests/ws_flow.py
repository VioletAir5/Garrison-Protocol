"""Run against an existing local service: python3 tests/ws_flow.py PORT."""

import json
import sys
import uuid
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from threading import Barrier
from urllib.request import ProxyHandler, Request, build_opener

from websockets.sync.client import connect


def uid():
    return str(uuid.uuid4())


class Client:
    def __init__(self, server, cleanup, credential=None):
        self.origin = server
        self.cleanup = cleanup
        self.credential = credential or self.post("/identity", {})["credential"]
        self.events = []
        self.view = None
        self.stream = None

    def post(self, path, payload):
        headers = {"Content-Type": "application/json"}
        if path == "/route":
            headers["Authorization"] = "Bearer " + self.credential
        request = Request(self.origin + path, json.dumps(payload).encode(), headers)
        with build_opener(ProxyHandler({})).open(request, timeout=5) as response:
            return json.load(response)

    def attach(self, intent, *, ping_interval=20, **target):
        args = dict(target)
        if intent == "create":
            args.setdefault("command_id", uid())
        route = self.post("/route", dict(intent=intent, request_id=uid(), **args))
        if intent == "create":
            retry = self.post("/route", dict(intent=intent, request_id=uid(), **args))
            assert retry["room_id"] == route["room_id"]
            assert retry["reservation"] == route["reservation"]

        url = self.origin.replace("http://", "ws://") + route["ws_path"]
        self.ws = connect(url, origin=self.origin, proxy=None, close_timeout=1,
                          open_timeout=5, ping_interval=ping_interval)
        self.cleanup.callback(self.ws.close)
        self.request("auth", credential=self.credential)
        if intent == "create":
            reply = self.request(intent, reservation=route["reservation"], command_id=args["command_id"])
        else:
            reply = self.request(intent, room_id=route["room_id"])
        self.mode = route.get("mode", "counter")
        self.room = route["room_id"]
        self.code = route.get("code", reply.get("code"))
        self.member = reply["member"]
        self.role = reply["role"]
        assert self.read()["op"] == "snapshot"
        return self

    def read(self):
        message = json.loads(self.ws.recv(timeout=5))
        op = message["op"]
        if op in ("ok", "error"):
            return message
        if op == "snapshot":
            assert self.stream != message["stream"] and message["seq"] == 0
            self.stream = message["stream"]
            self.seq = 0
        else:
            assert message["stream"] == self.stream
            self.seq += 1
            assert message["seq"] == self.seq, message
        if op in ("snapshot", "update"):
            self.view = message["view"]
            if self.mode == "garrison":
                assert self.view["mode"] == "garrison"
                assert (self.role == "player") == ("self" in self.view)
                assert (self.role == "player" and self.view["phase"] == "defense") == (
                    "total_remaining" in self.view
                )
            elif self.role == "spectator":
                assert set(self.view) == {"round"}, self.view
            else:
                assert set(self.view) == {"round", "self"}, self.view
                assert set(self.view["self"]) == {"count", "ready"}, self.view
        self.events.append(message)
        return message

    def request(self, op, error=None, **fields):
        request_id = uid()
        if op not in ("auth", "resume"):
            fields.setdefault("command_id", uid())
        self.ws.send(json.dumps(dict(op=op, request_id=request_id, **fields)))
        while True:
            reply = self.read()
            if reply["op"] in ("ok", "error"):
                assert reply["request_id"] == request_id
                if error:
                    assert reply["op"] == "error" and reply["code"] == error, reply
                else:
                    assert reply["op"] == "ok", reply
                return reply

    def wait_view(self, expected):
        while self.view != expected:
            self.read()

    def chats(self):
        return [e["text"] for e in self.events if e["op"] == "chat.event"]


def player(turn, count):
    return {"round": turn, "self": {"count": count, "ready": False}}


def exercise(port):
    origin = f"http://127.0.0.1:{port}"
    with ExitStack() as cleanup:
        a = Client(origin, cleanup).attach("create")
        b = Client(origin, cleanup).attach("join", code=a.code)
        observer = Client(origin, cleanup).attach("watch", code=a.code)
        other = Client(origin, cleanup).attach("create")
        assert a.room == b.room == observer.room and a.room != other.room
        assert a.view == b.view == player(1, 0)
        assert observer.view == {"round": 1}

        increment = uid()
        a.request("counter.add", command_id=increment, round=1)
        a.wait_view(player(1, 1))
        a.request("counter.add", command_id=increment, round=1)
        a.request("ready", command_id=increment, round=1, error="id_conflict")
        observer.request("counter.add", round=1, error="forbidden")
        observer.request("chat", text="拒绝", error="forbidden")
        chat = uid()
        a.request("chat", text="甲房消息", command_id=chat)
        a.request("chat", text="甲房消息", command_id=chat)
        # Acknowledgements act as barriers for earlier messages on each stream.
        observer.request("ready", round=1, error="forbidden")
        b.request("chat", text="乙的回复")
        other.request("chat", text="另一房间")
        assert observer.chats() == ["甲房消息"]
        assert b.chats().count("甲房消息") == 1
        assert "甲房消息" not in other.chats()
        assert a.view == player(1, 1) and b.view == player(1, 0)
        assert observer.view == {"round": 1}
        print("PASS room isolation, role views, permissions and idempotent commands")

        barrier = Barrier(2, timeout=5)
        ids = [uid(), uid()]

        def ready(client, command):
            barrier.wait()
            client.request("ready", command_id=command, round=1)

        with ThreadPoolExecutor(max_workers=2) as pool:
            list(pool.map(ready, [a, b], ids))
        a.wait_view(player(2, 1))
        b.wait_view(player(2, 0))
        observer.wait_view({"round": 2})
        for client, command in zip([a, b], ids):
            client.request("ready", command_id=command, round=1)
            client.request("ready", round=1, error="stale_round")
        observer.request("ready", round=2, error="forbidden")
        for client in (a, b, observer):
            assert [e["round"] for e in client.events if e["op"] == "round.advanced"] == [2]
        print("PASS concurrent ready and old-round retries")

        fresh = Client(origin, cleanup, a.credential).attach("resume", room_id=a.room)
        assert fresh.member == a.member and fresh.stream != a.stream
        a.ws.close()
        fresh.request("counter.add", round=2)
        fresh.wait_view(player(2, 2))
        b.ws.close()
        fresh.request("counter.add", round=2)
        fresh.wait_view(player(2, 3))
        fresh.request("ready", round=2)
        back = Client(origin, cleanup, b.credential).attach("resume", room_id=b.room)
        assert back.member == b.member and back.view == player(2, 0)
        back.request("ready", round=2)
        fresh.wait_view(player(3, 3))
        back.wait_view(player(3, 0))
        back.request("leave")
        replacement = Client(origin, cleanup).attach("join", code=a.code)
        assert replacement.member != b.member and replacement.view["self"]["count"] == 0
        print("PASS takeover, reconnect, offline operation, leave and new seat")


if __name__ == "__main__":
    exercise(int(sys.argv[1]))
