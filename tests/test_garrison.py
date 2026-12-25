"""Live protocol acceptance. Run with GARRISON_PORT set to the service port."""
import json
import unittest
from test_websocket import session

CAPS = ["cmd.v1", "view.v1", "garrison.v1"]


class Peer:
    def __init__(self, case, name, token=None, capabilities=CAPS):
        self.t = case
        self.ws = session()
        case.addCleanup(self.ws.close)
        self.serial = 0
        self.seq = 0
        self.room_id = None
        self.round = 1
        more = {"token": token} if token else {}
        welcome = self.call("hello", name=name, gp={"caps": capabilities}, **more)
        case.assertEqual(welcome["t"], "welcome")
        self.id = welcome["playerId"]
        self.token = welcome["token"]
        self.caps = welcome["gp"]["caps"]

    def recv(self):
        return json.loads(self.ws.recv(timeout=4))

    def send(self, t, **kwargs):
        self.serial += 1
        self.ws.send(json.dumps(dict(t=t, rid=self.serial, **kwargs)))

    def call(self, t, **kwargs):
        self.send(t, **kwargs)
        return self.ack()

    def ack(self):
        reply = self.recv()
        self.t.assertEqual(reply.get("rid"), self.serial, reply)
        return reply

    def push(self, kind, last=False):
        event = self.recv()
        self.t.assertEqual(event["t"], kind)
        gp = event["gp"]
        self.t.assertNotIn("rid", event)
        self.t.assertNotIn(self.token, json.dumps(event))
        if self.seq == 0:
            self.stream, self.room_id = gp["stream"], gp["roomId"]
        self.seq += 1
        self.t.assertEqual((gp["stream"], gp["roomId"], gp["seq"]),
                           (self.stream, self.room_id, self.seq))
        self.t.assertEqual(gp.get("snapshotEnd", False), last)
        if kind == "m.private":
            self.t.assertEqual(event["playerId"], self.id)
            self.own = event
        else:
            for field in ("offers", "gold", "slots", "frozen", "arsenal"):
                self.t.assertNotIn('"' + field + '"', json.dumps(event))
        if kind == "m.public":
            self.public = event
            self.round = event["round"]
        return event

    def snapshot(self, watch=False):
        self.seq = 0
        state = self.push("room.state")
        self.t.assertEqual(state["mode"], "garrison")
        self.code = state["code"]
        self.push("m.public", last=watch)
        if not watch:
            self.push("m.private", last=True)

    def enter(self, host=None, size=2, watch=False):
        kind = "room.spectate" if watch else "room.join"
        args = dict(code=host.code) if host else dict(mode="garrison", players=size)
        reply = self.call(kind if host else "room.create", gp={"commandId": "enter"}, **args)
        self.t.assertEqual(reply["t"], "ok", reply)
        self.snapshot(watch)

    def send_order(self, action, key=None, rnd=None, room=None, **args):
        gp = dict(commandId=key or f"key-{self.serial}", roomId=room or self.room_id,
                  round=self.round if rnd is None else rnd)
        if action == "ready":
            self.send("g.ready", gp=gp, **args)
        else:
            self.send("g.order", op=action, gp=gp, **args)

    def order(self, action, **args):
        self.send_order(action, **args)
        return self.ack()

    def private(self, action, **args):
        reply = self.order(action, **args)
        self.t.assertEqual(reply["t"], "ok", reply)
        return self.push("m.private")

    def ready(self, **args):
        self.t.assertEqual(self.order("ready", ready=True, **args)["t"], "ok")
        self.push("m.public")
        self.push("m.private")

    def barrier(self):
        self.t.assertEqual(self.call("ping", c=3)["t"], "pong")


class GameTests(unittest.TestCase):
    def test_legacy_and_dependencies(self):
        for caps in [["cmd.v1", "garrison.v1"], ["view.v1", "garrison.v1"], []]:
            p = Peer(self, "old", capabilities=caps)
            self.assertNotIn("garrison.v1", p.caps)
            gp = {"commandId": "create"} if "cmd.v1" in caps else {}
            self.assertEqual(p.call("room.create", gp=gp, mode="garrison", players=1)["t"], "error")

    def test_private_order_replay_permissions(self):
        a, b, w, outsider = [Peer(self, name) for name in "abwo"]
        a.enter()
        b.enter(a)
        a.push("room.state")
        a.push("m.public")
        w.enter(a, watch=True)
        for p in (a,b):
            p.push("room.state")
            p.push("m.public")
        outsider.enter(size=1)
        self.assertEqual(w.order("ready", ready=True)["code"], "SPECTATOR")
        self.assertEqual(w.order("buy", **{"from": 0})["code"], "SPECTATOR")
        for value in [-1, 3, True, 1.5, "1", 2**63]:
            self.assertEqual(a.order("buy", **{"from": value})["code"], "BAD_MSG")
        self.assertEqual(a.order("buy", room=outsider.room_id, **{"from": 0})["code"],
                         "ROOM_NOT_FOUND")
        self.assertEqual(a.order("resolve", damage=0)["code"], "BAD_MSG")
        own = a.private("buy", key="once", playerId=b.id, seat=1, gold=999, **{"from": 0})
        self.assertEqual((own["gold"],own["slots"][5]["kind"]), (7,"bolt"))
        self.assertEqual(a.order("buy", key="once", **{"from": 0})["t"], "ok")
        self.assertEqual(a.order("buy", key="once", **{"from": 1})["gp"]["reason"],
                         "COMMAND_CONFLICT")
        for p in (a,b,w,outsider):
            p.barrier()
        a.private("move", **{"from": 5, "to": 1})
        a.private("freeze", value=True)
        a.ready()
        b.push("m.public")
        self.assertEqual(b.push("m.private")["gold"], 9)
        self.assertEqual(w.push("m.public")["readyCount"], 1)
        self.assertEqual(a.order("reroll")["code"], "LOCKED")
        w.barrier()
        outsider.barrier()
        b.ready()
        a.push("m.public")
        self.assertEqual(a.push("m.private")["offers"], [None,"frost","rail"])
        self.assertEqual(w.push("m.public")["round"], 2)
        w.barrier()
        outsider.barrier()

    def test_four_lines_and_one_relay(self):
        peers = [Peer(self, "lane" + str(i)) for i in range(4)]
        for i, p in enumerate(peers):
            p.enter(peers[0] if i else None, size=4)
            for other in peers[:i]:
                other.push("room.state")
                other.push("m.public")
        for p in peers:
            p.private("buy", **{"from": 2})
            p.private("move", **{"from": 5, "to": 4})
        # Each client writes before any waits for its ready response.
        for p in peers:
            p.send_order("ready", ready=True)
        views = []
        for p in peers:
            frames = [p.recv() for _ in range(9)]
            receipts = [f for f in frames if f["t"] == "ok"]
            self.assertEqual([f["rid"] for f in receipts], [p.serial])
            events = [f for f in frames if f["t"] != "ok"]
            self.assertEqual([f["gp"]["seq"] for f in events],
                             list(range(p.seq + 1, p.seq + 9)))
            self.assertEqual([f["playerId"] for f in events[1::2]], [p.id] * 4)
            self.assertEqual([f["readyCount"] for f in events[::2]], [1, 2, 3, 0])
            self.assertEqual(events[-2]["round"], 2)
            self.assertFalse(events[-1]["ready"])
            views.append(events[-2]["history"])
            p.barrier()
        self.assertTrue(all(v == views[0] for v in views))
        report, = views[0]
        self.assertEqual(len(report["lanes"]), 4)
        self.assertEqual(sum(l["kills"] for l in report["lanes"]), 0)
        saved = sum(l["saved"] for l in report["lanes"])
        self.assertGreater(saved, 0)
        self.assertEqual(report["after"], 20 - (16 - saved))

    def test_ready_race_and_reconnect(self):
        a,b = Peer(self,"a"),Peer(self,"b")
        a.enter()
        b.enter(a)
        a.push("room.state")
        a.push("m.public")
        for p in (a,b):
            p.send_order("ready",key="r1",ready=True)
        for p in (a,b):
            frames = [p.recv() for _ in range(5)]
            replies = [f for f in frames if f["t"]=="ok"]
            self.assertEqual(len(replies),1)
            events = [f for f in frames if f["t"]!="ok"]
            self.assertEqual([f["gp"]["seq"] for f in events],list(range(p.seq+1,p.seq+5)))
            p.seq += 4
            self.assertEqual([f["round"] for f in events if f["t"]=="m.public"],[1,2])
            self.assertEqual(events[-2]["hp"],2)
            self.assertEqual(len(events[-2]["history"]),1)
            p.round = 2
            self.assertEqual(p.order("ready",key="r1",rnd=1,ready=True)["t"],"ok")
            self.assertEqual(p.order("ready",key="late",rnd=1,ready=True)["gp"]["reason"],
                             "STALE_ROUND")
            p.barrier()
        a.ready()
        b.push("m.public")
        b.push("m.private")
        a.ws.close()
        b.push("room.state")
        self.assertEqual(b.push("m.public")["readyCount"],0)
        b.private("reroll")
        restored = Peer(self,"a",a.token)
        restored.snapshot()
        self.assertEqual(restored.public["hp"],2)
        self.assertFalse(restored.own["ready"])
        self.assertEqual(restored.order("ready",key="r1",rnd=1,ready=True)["t"],"ok")
        restored.barrier()
        b.push("room.state")
        b.push("m.public")
        restored.ready()
        b.push("m.public")
        b.push("m.private")
        b.ready()
        self.assertEqual(b.public["phase"],"LOST")
        self.assertEqual(b.order("reroll")["code"],"MATCH_OVER")

    def test_campaign_and_terminal_snapshot(self):
        p = Peer(self,"solo")
        p.enter(size=1)
        for offer,slot in [(0,1),(1,2),(2,3)]:
            p.private("buy", **{"from":offer})
            p.private("move", **{"from":5,"to":slot})
        while p.public["phase"] == "PREP":
            for i,kind in enumerate(p.own["offers"]):
                if not kind or p.own["arsenal"][kind]["cost"] > p.own["gold"]:
                    continue
                dst = None
                for j,u in enumerate(p.own["slots"][:5]):
                    if u is None:
                        dst = j
                    elif u["tier"]==1 and u["kind"]==kind:
                        dst = j
                        break
                if dst is not None:
                    p.private("buy", **{"from":i})
                    p.private("move", **{"from":5,"to":dst})
            p.ready()
            self.assertLessEqual(len(p.public["history"]),6)
        self.assertIn(p.public["phase"],["WON","LOST"])
        self.assertEqual(len(p.public["history"]),p.public["round"])
        self.assertEqual(p.public["history"][-1]["after"],p.public["hp"])
        before = p.public["history"]
        p.call("state.resync")
        p.snapshot()
        self.assertEqual(before,p.public["history"])

    def test_leave_resets_private_ready_and_allows_refill(self):
        a, b = Peer(self, "a"), Peer(self, "b")
        a.enter()
        b.enter(a)
        a.push("room.state")
        a.push("m.public")
        a.ready()
        b.push("m.public")
        b.push("m.private")
        reply = b.call("room.leave", gp={"commandId": "exit", "roomId": b.room_id})
        self.assertEqual(reply["t"], "ok")
        a.push("room.state")
        self.assertEqual(a.push("m.public")["readyCount"], 0)
        self.assertFalse(a.push("m.private")["ready"])
        a.private("reroll")
        Peer(self, "new").enter(a)
        a.push("room.state")
        self.assertEqual(a.push("m.public")["phase"], "PREP")

    def test_leave_aborts_started_game(self):
        a,b=Peer(self,"a"),Peer(self,"b")
        a.enter()
        b.enter(a)
        a.push("room.state")
        a.push("m.public")
        a.ready()
        b.push("m.public")
        b.push("m.private")
        b.ready()
        a.push("m.public")
        a.push("m.private")
        self.assertEqual(b.call("room.leave",gp={"commandId":"exit","roomId":b.room_id})["t"],"ok")
        a.push("room.state")
        self.assertEqual(a.push("m.public")["phase"],"ABORTED")
        a.push("m.private")
        self.assertEqual(b.call("room.join",code=a.code,gp={"commandId":"again"})["code"],
                         "MATCH_CLOSED")

if __name__ == "__main__":
    unittest.main(verbosity=2)
