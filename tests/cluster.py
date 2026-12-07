"""Integration test using two RoomService processes, Redis and Nginx."""
import json
import os
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from pathlib import Path
import signal
import socket
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Barrier
import time
from urllib.error import HTTPError, URLError
from urllib.request import ProxyHandler, build_opener

from websockets.sync.client import connect

from garrison import exercise as exercise_garrison
from ws_flow import Client, player, uid


PUBLIC = "http://127.0.0.1:18080"
NODE_A = "http://127.0.0.1:18081"
NODE_B = "http://127.0.0.1:18082"
REDIS_PORT = "16379"


def get(origin, path):
    with build_opener(ProxyHandler({})).open(origin + path, timeout=1) as response:
        return response.read()


def eventually(check, seconds=8):
    end = time.monotonic() + seconds
    while True:
        try:
            value = check()
            if value:
                return value
        except (OSError, URLError):
            if time.monotonic() >= end:
                raise
        if time.monotonic() >= end:
            raise AssertionError("condition timed out")
        time.sleep(0.05)


def launch(stack, args, cwd):
    log = stack.enter_context(open(cwd / f"process-{uid()}.log", "w+"))
    proc = subprocess.Popen(args, cwd=cwd, stdout=log, stderr=log)

    def stop():
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        if proc.returncode not in (0, -signal.SIGTERM, -signal.SIGKILL):
            log.seek(0)
            sys.stderr.write(log.read())

    stack.callback(stop)
    return proc


def status(client, payload, code, *, allow_pending=False):
    try:
        client.post("/route", {"request_id": uid(), **payload})
    except HTTPError as error:
        assert json.load(error)["code"] == code, str(error)
        if code == "directory_unavailable":
            assert error.code == 503
        return True
    if allow_pending:
        return False
    raise AssertionError(f"request unexpectedly succeeded: {payload}")


def node(stack, binary, cwd, port, name):
    return launch(stack, [
        binary, "--port", str(port), "--node-id", name,
        "--public-host", "127.0.0.1:18080", "--redis-port", REDIS_PORT,
    ], cwd)


def main(binary, nginx):
    # Ensure the ports belong to this run before launching temporary processes.
    with ExitStack() as sockets:
        for port in (18080, 18081, 18082, int(REDIS_PORT)):
            sock = sockets.enter_context(socket.socket())
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.bind(("127.0.0.1", port))

    config = Path(__file__).resolve().parents[1] / "deploy" / "nginx.conf"
    with TemporaryDirectory() as temp, ExitStack() as stack:
        root = Path(temp)
        redis = launch(stack, [
            "redis-server", "--bind", "127.0.0.1", "--port", REDIS_PORT,
            "--save", "", "--appendonly", "no",
        ], root)
        eventually(lambda: subprocess.run(
            ["redis-cli", "-p", REDIS_PORT, "PING"], capture_output=True
        ).stdout.strip() == b"PONG")
        a = node(stack, binary, root, 18081, "node-a")
        b = node(stack, binary, root, 18082, "node-b")
        boot_a = json.loads(eventually(lambda: get(NODE_A, "/healthz")))["boot_id"]
        eventually(lambda: get(NODE_B, "/healthz"))
        nginx_cmd = [nginx, "-p", temp, "-c", str(config)]
        subprocess.run([*nginx_cmd, "-t"], cwd=root, check=True)
        launch(stack, [*nginx_cmd, "-g", "daemon off;"], root)
        assert b"GARRISON PROTOCOL" in eventually(lambda: get(PUBLIC, "/"))

        a_host = Client(PUBLIC, stack)
        command = uid()
        create = {"intent": "create", "command_id": command}
        barrier = Barrier(2, timeout=5)

        def reserve(origin):
            remote = Client(origin, stack, a_host.credential)
            barrier.wait()
            return remote.post("/route", {**create, "request_id": uid()})

        with ThreadPoolExecutor(max_workers=2) as threads:
            left, right = threads.map(reserve, [NODE_A, NODE_B])
        assert left["node_id"] == "node-a"
        assert all(left[k] == right[k] for k in ("room_id", "reservation", "code", "ws_path"))
        assert status(a_host, {"intent": "join", "code": left["code"]}, "not_ready")

        with connect(PUBLIC.replace("http", "ws") + "/ws/node-b", origin=PUBLIC, proxy=None) as ws:
            wrong = Client(PUBLIC, stack, a_host.credential)
            wrong.ws = ws
            wrong.request("auth", credential=wrong.credential)
            wrong.request("create", command_id=command, reservation=left["reservation"], error="wrong_node")
        assert status(a_host, {"intent": "join", "code": left["code"]}, "not_ready")

        a_host.attach("create", command_id=command)
        a_peer = Client(PUBLIC, stack).attach("join", code=a_host.code)
        watch = Client(PUBLIC, stack).attach("watch", code=a_host.code)
        b_host = Client(PUBLIC, stack).attach("create")
        b_peer = Client(PUBLIC, stack).attach("join", code=b_host.code)
        assert a_host.room == a_peer.room == watch.room == left["room_id"]
        assert b_host.room == b_peer.room != a_host.room
        for client in (a_host, a_peer, watch, b_host, b_peer):
            path = "/ws/node-a" if client.room == a_host.room else "/ws/node-b"
            assert client.ws.request.path == path
        with connect(PUBLIC.replace("http", "ws") + "/ws/node-b", origin=PUBLIC, proxy=None) as ws:
            wrong.ws = ws
            wrong.request("auth", credential=wrong.credential)
            wrong.request("join", room_id=a_host.room, error="wrong_node")
        print("PASS atomic reservations and Nginx room affinity")

        os.kill(a.pid, signal.SIGUSR1)
        eventually(lambda: json.loads(get(NODE_A, "/healthz"))["draining"])
        # Wait until the shared lease contains the draining flag.
        eventually(lambda: b'"draining":true' in subprocess.check_output(
            ["redis-cli", "-p", REDIS_PORT, "HGET", "gp:nodes", "node-a"]
        ))
        for _ in range(3):
            new = Client(PUBLIC, stack).attach("create")
            assert new.ws.request.path == "/ws/node-b"

        a_host.request("counter.add", round=1)
        a_host.wait_view(player(1, 1))
        a_host.ws.close()
        recovered = Client(PUBLIC, stack, a_host.credential).attach("resume", room_id=a_host.room)
        assert recovered.ws.request.path == "/ws/node-a"
        assert recovered.view == player(1, 1)
        recovered.request("ready", round=1)
        a_peer.request("ready", round=1)
        watch.wait_view({"round": 2})
        print("PASS A drains, new rooms use B, and A can still resume and advance")

        a.kill()
        assert a.wait(timeout=5) == -signal.SIGKILL
        eventually(lambda: status(
            b_host, {"intent": "join", "code": left["code"]}, "room_gone", allow_pending=True
        ))
        assert status(a_host, create, "room_gone")
        assert status(a_host, {"intent": "resume", "room_id": a_host.room}, "room_gone")
        b_host.request("ready", round=1)
        b_peer.request("ready", round=1)
        b_peer.wait_view(player(2, 0))
        assert Client(PUBLIC, stack).attach("create").ws.request.path == "/ws/node-b"
        print("PASS A crash invalidates only A rooms")

        node(stack, binary, root, 18081, "node-a")
        fresh_boot = json.loads(eventually(lambda: get(NODE_A, "/healthz")))["boot_id"]
        assert fresh_boot != boot_a
        assert status(a_host, create, "room_gone")
        assert status(b_host, {"intent": "watch", "code": left["code"]}, "room_gone")
        paths = {Client(PUBLIC, stack).attach("create").ws.request.path for _ in range(2)}
        assert paths == {"/ws/node-a", "/ws/node-b"}
        print("PASS fresh boot can take new rooms and cannot recover the old ones")

        # Suspend our isolated Redis fixture while both control workers are busy.
        os.kill(redis.pid, signal.SIGSTOP)
        try:
            with ThreadPoolExecutor(max_workers=2) as threads:
                payload = {"intent": "resume", "room_id": b_host.room}
                waiting = [threads.submit(status, b_host, payload, "directory_unavailable")
                           for _ in range(2)]
                b_host.request("ready", round=2)
                b_peer.request("ready", round=2)
                b_peer.wait_view(player(3, 0))
                assert all(result.result(timeout=3) for result in waiting)
        finally:
            os.kill(redis.pid, signal.SIGCONT)
        print("PASS Redis timeout returns 503 while existing players still advance")
        exercise_garrison(PUBLIC)


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()), sys.argv[2] if len(sys.argv) > 2 else "nginx")
