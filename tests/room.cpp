#include "room/Room.hpp"

#include <chrono>
#include <stdexcept>
#include <vector>

using namespace std::chrono_literals;
using Room = gp::Room;
using Json = Room::Json;

namespace
{
void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct Client
{
    std::vector<Json> received;

    Room::Sink sink()
    {
        return [this](Json frame) { received.push_back(std::move(frame)); };
    }

    const Json& last() const { return received.back(); }
};

Json request(const char* op, const char* id)
{
    return {{"op", op}, {"request_id", id}, {"command_id", id}};
}

Json play(const char* op, const char* id, int round = 1)
{
    auto value = request(op, id);
    value["round"] = round;
    return value;
}

void play_round(bool reverse)
{
    Room room("R", "ABCD");
    Client a, b, watcher, other;
    auto ea = room.attach("a", request("create", "a1"), a.sink());
    auto eb = room.attach("b", request("join", "b1"), b.sink());
    auto ew = room.attach("w", request("watch", "w1"), watcher.sink());
    check(watcher.last().at("view") == Json{{"round", 1}}, "spectator snapshot leaked");
    check(!room.attach("c", request("join", "c1"), other.sink()), "third player joined");

    auto increment = play("counter.add", "a2");
    room.apply("a", ea, increment);
    check(a.last().at("view").at("self").at("count") == 1, "counter missing");
    check(b.received.size() == 2 && watcher.received.size() == 2, "private update leaked");
    room.apply("w", ew, play("counter.add", "w2"));
    check(watcher.last().at("code") == "forbidden", "spectator changed game");

    auto ar = play("ready", "a3");
    auto br = play("ready", "b3");
    if (reverse)
        room.apply("b", eb, br);
    room.apply("a", ea, ar);
    if (!reverse)
        room.apply("b", eb, br);
    check(a.last().at("view").at("self") == Json{{"ready", false}, {"count", 1}},
          "round did not reset readiness and preserve count");
    check(b.last().at("view").at("self") == Json{{"ready", false}, {"count", 0}},
          "second player's state incorrect");
    check(watcher.last().at("view") == Json{{"round", 2}}, "round did not advance");
    check(watcher.received.size() == 5, "expected one round event and one update");
    br["request_id"] = "retry";
    room.apply("b", eb, br);
    check(b.last().at("applied_round") == 1 && b.last().at("request_id") == "retry",
          "duplicate did not return the original receipt");
    room.apply("b", eb, play("ready", "b4"));
    check(b.last().at("code") == "stale_round", "old round accepted");
    room.apply("b", eb, play("counter.add", "b3", 2));
    check(b.last().at("code") == "id_conflict", "conflicting replay accepted");
    check(watcher.received.size() == 5, "duplicate broadcast");
}

void resume_and_expire()
{
    Room room("R", "ABCD");
    Room::Time now{};
    Client a, b, next, last, outsider;
    auto ea = room.attach("a", request("create", "a1"), a.sink(), now);
    auto eb = room.attach("b", request("join", "b1"), b.sink(), now);
    room.apply("b", eb, play("counter.add", "b2"), now);
    room.detach("b", eb, now);
    room.apply("a", ea, play("counter.add", "a2"), now);
    room.apply("a", ea, play("ready", "a3"), now);
    check(a.last().at("view").at("self").at("ready"), "offline seat blocked opponent");

    auto resume = request("resume", "r");
    auto live = room.attach("b", resume, next.sink(), now + 59s);
    check(live && next.last().at("view").at("self").at("count") == 1, "lost counter");
    room.detach("b", eb, now + 59s);
    room.expire(now + 60s);
    check(!room.apply("b", eb, play("ready", "b3"), now + 61s), "old epoch accepted");
    room.apply("b", live, play("counter.add", "b2"), now + 61s);
    check(next.last().at("op") == "ok", "retry mutated counter");
    room.apply("b", live, play("ready", "b3"), now + 61s);
    check(next.last().at("view").at("round") == 2, "reconnected player could not advance");
    auto replacement = room.attach("b", resume, last.sink(), now + 62s);
    check(next.last().at("op") == "replaced", "previous connection still bound");
    room.detach("b", live, now + 62s);
    room.detach("b", replacement, now + 63s);
    check(!room.attach("b", resume, outsider.sink(), now + 123s), "expired seat reclaimed");
    check(outsider.last().at("code") == "resume_expired", "expiry error missing");
    check(a.last().at("view").at("round") == 3, "departed player's round still valid");
}

void chat_and_leave()
{
    Room room("R", "ABCD"), separate("S", "EFGH");
    Client player, viewer, stranger, retry;
    auto epoch = room.attach("p", request("create", "p1"), player.sink());
    room.attach("v", request("watch", "v1"), viewer.sink());
    separate.attach("s", request("create", "s1"), stranger.sink());
    auto chat = request("chat", "p2");
    chat["text"] = "hello";
    room.apply("p", epoch, chat);
    room.apply("p", epoch, chat);
    check(viewer.received.size() == 3 && viewer.last().at("text") == "hello",
          "wrong chat delivery count");
    check(stranger.received.size() == 2, "cross-room chat");
    auto leave = request("leave", "p3");
    check(!room.apply("p", epoch, leave), "leave kept binding");
    check(room.closed() && viewer.last().at("op") == "room.closed", "room stayed open");
    room.attach("p", leave, retry.sink());
    check(retry.last().at("left") == "R", "missing leave receipt");
}
void garrison_async_results()
{
    Room room("G", "GARR", gp::Mode::garrison);
    Client a, b, observer, resumed;
    const auto now = Room::Time{};
    const auto ea = room.attach("a", request("create", "a1"), a.sink(), now);
    const auto eb = room.attach("b", request("join", "b1"), b.sink(), now);
    const auto ew = room.attach("w", request("watch", "w1"), observer.sink(), now);
    auto guard = play("guard.set", "a2");
    guard["amount"] = 3;
    room.apply("a", ea, guard, now);
    check(a.last().at("view").at("self").at("guard") == 3, "private guard missing");
    check(b.received.size() == 2 && observer.received.size() == 2, "guard leaked");
    auto switch_lane = request("watch.lane", "w2");
    switch_lane["lane"] = 1;
    const auto original = observer.last().at("stream");
    room.apply("w", ew, switch_lane, now);
    check(observer.last().at("op") == "snapshot" && observer.last().at("stream") != original &&
          observer.last().at("view").at("lane").at("id") == 1, "spectator stream did not reset");
    auto snapshot = observer.last();
    room.apply("w", ew, switch_lane, now);
    check(observer.last().at("op") == "ok", "duplicate switching produced a snapshot");
    check(!snapshot.at("view").contains("self"), "spectator received private choices");

    std::vector<gp::LaneTask> queued;
    auto submit = [&](const auto& tasks) {
        queued.insert(queued.end(), tasks.begin(), tasks.end());
        return true;
    };
    room.apply("a", ea, play("ready", "a3"), now, submit);
    room.apply("b", eb, play("ready", "b2"), now, [](const auto&) { return false; });
    check(b.last().at("code") == "busy", "queue saturation did not reject ready");
    room.apply("b", eb, play("ready", "b2"), now, submit);
    room.apply("b", eb, play("ready", "b2"), now, submit);
    check(queued.size() == 2, "ready submitted duplicate tasks");
    check(queued[0].guard == 3 && queued[1].guard == 0, "worker input did not freeze");
    check(observer.last().at("view").at("phase") == "battle", "battle did not start");
    const auto a_frames = a.received.size();
    const auto east = gp::simulate_lane(queued[1]);
    auto wrong_id = east;
    ++wrong_id.id;
    room.complete_battle(wrong_id, now);
    check(observer.last().at("view").at("phase") == "battle" &&
          !observer.last().at("view").at("lane").contains("remaining"), "unknown task was applied");
    room.complete_battle(east, now);
    const auto observer_frames = observer.received.size();
    room.complete_battle(east, now);
    check(observer.received.size() == observer_frames && a.received.size() == a_frames,
          "duplicate or other lane was published");
    check(observer.last().at("view").at("phase") == "battle", "only one path triggered defense");

    room.complete_battle(gp::simulate_lane(queued[0]), now);
    check(a.last().at("view").at("phase") == "defense", "defense did not start");
    auto defense = play("defense.commit", "a4");
    defense["amount"] = 2;
    room.apply("a", ea, defense, now);
    room.detach("a", ea, now);
    auto live = room.attach("a", request("resume", "a5"), resumed.sink(), now);
    check(live && resumed.last().at("view").at("self").at("support") == 2, "support lost on resume");
    room.detach("a", ea, now);
    defense = play("defense.commit", "b3");
    defense["amount"] = 1;
    room.apply("b", eb, defense, now);
    check(resumed.last().at("view").at("base") == 2 && resumed.last().at("view").at("damage") == 1,
          "settlement incorrect or connection fenced incorrectly");
    room.apply("b", eb, defense, now);
    check(b.last().at("applied_round") == 1, "settlement reply was not idempotent");
    room.apply("a", live, play("ready", "a6"), now, submit);
    room.apply("b", eb, play("ready", "b4"), now, submit);
    room.apply("a", live, play("ready", "a7", 2), now, submit);
    room.apply("b", eb, play("ready", "b5", 2), now, submit);
    check(queued.size() == 4, "new wave did not schedule");
    room.complete_battle(east, now);
    check(observer.last().at("view").at("phase") == "battle" &&
          !observer.last().at("view").at("lane").contains("remaining"), "old wave result was applied");
    room.apply("b", eb, request("leave", "b6"), now);
    room.complete_battle(gp::simulate_lane(queued[2]), now);
    room.complete_battle(gp::simulate_lane(queued[3]), now);
    check(resumed.last().at("view").at("round") == 3 && resumed.last().at("view").at("wave") == 2 &&
          resumed.last().at("view").at("base") == 2 &&
          resumed.last().at("view").at("phase") == "prepare", "leave did not fence old tasks");
}

} // namespace

int main()
{
    play_round(false);
    play_round(true);
    resume_and_expire();
    chat_and_leave();
    garrison_async_results();
}
