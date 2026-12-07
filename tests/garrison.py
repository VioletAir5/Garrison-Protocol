"""Exercise the full Garrison rules through the service HTTP and WebSocket APIs."""
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from threading import Barrier
from urllib.error import HTTPError

from ws_flow import Client, uid


def wait(client, predicate):
    for _ in range(16):
        if predicate(client.view):
            return
        client.read()
    raise AssertionError(f"expected view did not arrive: {client.view}")


def phase(client, value):
    wait(client, lambda view: view["phase"] == value)


def exercise(origin):
    with ExitStack() as cleanup:
        a = Client(origin, cleanup)
        command = uid()
        create = {"intent": "create", "request_id": uid(), "command_id": command}
        try:
            a.post("/route", {**create, "mode": "unknown"})
        except HTTPError as error:
            assert json.load(error)["code"] == "bad_message"
        else:
            raise AssertionError("unknown mode accepted")

        a.attach("create", mode="garrison", command_id=command)
        try:
            a.post("/route", {**create, "mode": "counter"})
        except HTTPError as error:
            assert json.load(error)["code"] == "id_conflict"
        else:
            raise AssertionError("creating again changed room mode")

        b = Client(origin, cleanup).attach("join", code=a.code)
        viewer = Client(origin, cleanup).attach("watch", code=a.code)
        assert a.view["lane"]["id"] == 0 and b.view["lane"]["id"] == 1
        old_stream = viewer.stream
        viewer.request("watch.lane", lane=1)
        event = viewer.read()
        assert event["op"] == "snapshot" and viewer.stream != old_stream
        assert viewer.view["lane"]["id"] == 1
        viewer.request("guard.set", round=1, amount=1, error="forbidden")
        a.request("watch.lane", lane=1, error="forbidden")
        a.request("guard.set", round=1, amount=2**64 - 1, error="bad_message")
        fresh = Client(origin, cleanup, viewer.credential).attach("resume", room_id=a.room)
        viewer.ws.close()
        assert fresh.view["lane"]["id"] == 1 and fresh.stream != viewer.stream

        for wave in (1, 2, 3):
            a.request("guard.set", round=wave, amount=3)
            b.request("guard.set", round=wave, amount=4 if wave == 1 else 5)
            wait(a, lambda v: v["self"]["guard"] == 3)
            wait(b, lambda v: v["self"]["guard"] == (4 if wave == 1 else 5))

            barrier = Barrier(2, timeout=5)

            def ready(client):
                barrier.wait()
                client.request("ready", round=wave)

            with ThreadPoolExecutor(max_workers=2) as pool:
                list(pool.map(ready, (a, b)))
            for client in (a, b, fresh):
                phase(client, "defense")
            assert fresh.view["lane"]["id"] == 1 and "total_remaining" not in fresh.view
            assert a.view["total_remaining"] == b.view["total_remaining"] == (0, 1, 3)[wave - 1]
            a.request("defense.commit", round=wave, amount=3, error="bad_message")
            a.request("defense.commit", round=wave, amount=(0, 1, 2)[wave - 1])
            a.request("defense.commit", round=wave, amount=0, error="already_committed")
            defense = uid()
            b.request("defense.commit", round=wave, amount=0, command_id=defense)
            b.request("defense.commit", round=wave, amount=0, command_id=defense)
            for client in (a, b, fresh):
                phase(client, "settled")
                assert client.view["base"] == (3, 3, 2)[wave - 1]
            if wave < 3:
                a.request("ready", round=wave)
                b.request("ready", round=wave)
                phase(a, "prepare")
                phase(b, "prepare")
                phase(fresh, "prepare")
                assert a.view["wave"] == b.view["wave"] == wave + 1

        assert fresh.view["outcome"] == "won"
        a.request("ready", round=3, error="game_over")
        print("PASS Garrison victory, lane subscription, private views and settlement replay")

        x = Client(origin, cleanup).attach("create", mode="garrison")
        y = Client(origin, cleanup).attach("join", code=x.code)
        y.request("guard.set", round=1, amount=1)
        x.request("ready", round=1)
        y.request("ready", round=1)
        phase(x, "defense")
        phase(y, "defense")
        x.request("defense.commit", round=1, amount=0)
        y.request("defense.commit", round=1, amount=0)
        phase(x, "settled")
        assert x.view["base"] == 0 and x.view["outcome"] == "lost"
        y.request("guard.set", round=1, amount=5, error="game_over")
        y.request("leave")
        replacement = Client(origin, cleanup).attach("join", code=x.code)
        assert replacement.view["outcome"] == "lost" and replacement.view["self"]["guard"] == 0
        assert "support" not in replacement.view["self"]
        print("PASS Garrison loss, terminal state rejects writes and replacement gets a private seat")


if __name__ == "__main__":
    exercise(f"http://127.0.0.1:{sys.argv[1]}")
