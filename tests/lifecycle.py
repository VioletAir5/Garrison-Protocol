"""Local integration checks. Starts and stops its own room_service processes."""
import json
import socket
import subprocess
import sys
from contextlib import ExitStack, contextmanager
from tempfile import TemporaryFile
from urllib.error import HTTPError
from urllib.request import ProxyHandler, build_opener

from ws_flow import Client, player, uid


@contextmanager
def service(binary, port, log):
    with subprocess.Popen(
        [binary, "--listen", "127.0.0.1", "--port", str(port)],
        stdout=subprocess.PIPE, stderr=log, text=True
    ) as proc:
        try:
            assert proc.stdout.readline().startswith("RoomService "), "startup failed"
            origin = f"http://127.0.0.1:{port}"
            with build_opener(ProxyHandler({})).open(origin + "/healthz", timeout=5) as r:
                yield origin, json.load(r)["boot_id"]
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                raise


def exercise(binary, port):
    with TemporaryFile() as log:
        with service(binary, port, log) as (origin, boot), ExitStack() as stack:
            host = Client(origin, stack).attach("create")
            slow = Client(origin, stack).attach("watch", code=host.code, ping_interval=None)
            slow.ws.socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            other = Client(origin, stack).attach("create")
            peer = Client(origin, stack).attach("join", code=other.code)
            # Do not drain the spectator. Escaped control characters fill TCP buffers
            # quickly. Rotate senders to stay within each identity's receipt budget.
            for i in range(20):
                with ExitStack() as guests:
                    guest = Client(origin, guests).attach("join", code=host.code)
                    for j in range(200):
                        guest.request("chat", text="\x01" * 256)
                        if j % 16 == 0:
                            host.request("counter.add", round=guest.view["round"])
                    other.request("ready", round=i + 1)
                    peer.request("ready", round=i + 1)
                    other.wait_view(player(i + 2, 0))
                    guest.request("leave")
                if log.tell():
                    break
            log.seek(0)
            assert b"slow_consumer" in log.read(), "no overflow observed on this host"
            friend = Client(origin, stack).attach("join", code=host.code)
            turn = friend.view["round"]
            host.request("ready", round=turn)
            friend.request("ready", round=turn)
            friend.wait_view(player(turn + 1, 0))
            print("PASS slow spectator overflow and both rooms progressing")

        with service(binary, port, log) as (origin, next_boot), ExitStack() as stack:
            assert boot != next_boot
            for client, status, reason in [
                (host, 401, "unauthorized"), (Client(origin, stack), 400, "room_gone")
            ]:
                try:
                    client.post("/route", dict(intent="resume", request_id=uid(), room_id=host.room))
                except HTTPError as error:
                    assert error.code == status and json.load(error)["code"] == reason
                else:
                    raise AssertionError("old room accepted after restart")
            print("PASS new boot, old identity and old room rejected")


if __name__ == "__main__":
    exercise(sys.argv[1], int(sys.argv[2]))
