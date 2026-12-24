#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "room/RoomManager.hpp"

namespace
{
using namespace room;
using enum RoomResult;

void check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void expectSeat(const Room& room, const PlayerId& id, Seat expected)
{
    auto member = room.findMember(id);
    check(member && member->playerId() == id, "成员身份不匹配");
    auto p = member->participant();
    check(p && !member->isSpectator(), "应为参战玩家");
    check(p->seat == expected, "席位分配错误");
    check(!p->ready, "初始状态应为未准备");
}

void lookup()
{
    Room r(1, "A123");
    check(!r.findMember("alice"), "查不到时应返回 nullptr");
    check(!r.contains("alice"), "空房间不应有 Alice");
    check(r.size() == 0 && r.isEmpty(), "查询不应新增成员");
}

void capacity()
{
    Room r(1, "A123");
    check(!r.isFull(), "空房间应该有空位");
    check(r.join("a", JoinAs::Player) == Ok, "a 加入失败");
    check(r.join("b", JoinAs::Player) == Ok, "b 加入失败");
    check(r.leave("b") == Ok && !r.isFull(), "第二席没有释放");
    check(r.join("watch", JoinAs::Spectator) == Ok, "观战失败");
    check(
        r.join("c", JoinAs::Player) == Ok && r.isFull(),
        "第二席无法补位"
    );
    expectSeat(r, "a", 0);
    expectSeat(r, "c", 1);
    check(r.leave("watch") == Ok && r.isFull(), "观众退出改变了席位");
}

void join()
{
    Room r(1, "A123");
    check(
        r.join("watch", JoinAs::Spectator) == Ok,
        "第一位观众加入失败"
    );
    check(r.join("a", JoinAs::Player) == Ok, "第一位玩家加入失败");
    check(!r.isFull(), "观众不应占席");
    expectSeat(r, "a", 0);
    check(
        r.join("b", JoinAs::Player) == Ok && r.isFull(),
        "两席应满"
    );
    expectSeat(r, "b", 1);

    check(
        r.join("a", JoinAs::Player) == AlreadyInRoom,
        "重复优先于满员检查"
    );
    check(
        r.join("a", JoinAs::Spectator) == AlreadyInRoom,
        "不能重复加入以切换身份"
    );
    check(
        r.join("c", JoinAs::Player) == RoomFull,
        "第三名玩家应被拒绝"
    );
    check(!r.contains("c") && r.size() == 3, "失败留下了成员");
    check(r.join("d", JoinAs::Spectator) == Ok, "满员仍可观战");
    auto viewer = r.findMember("d");
    check(
        viewer && viewer->isSpectator() && !viewer->participant(),
        "观众不能有参战数据"
    );
    expectSeat(r, "a", 0);
}

void leave()
{
    Room r(1, "A123");
    check(r.join("a", JoinAs::Player) == Ok, "a 加入失败");
    check(r.join("b", JoinAs::Player) == Ok, "b 加入失败");
    check(r.leave("a") == Ok && !r.isFull(), "离开没有释放席位");
    check(r.leave("a") == NotInRoom && !r.contains("a"), "重复退出");
    check(r.join("c", JoinAs::Player) == Ok, "补位失败");
    expectSeat(r, "b", 1);
    expectSeat(r, "c", 0);
    check(
        r.leave("b") == Ok && r.leave("c") == Ok && r.isEmpty(),
        "最后一人离开后应为空"
    );
}

void indexes()
{
    RoomManager m;
    check(!m.findRoom(1), "未知 ID");
    check(!m.findByCode("A123"), "未知房码");
    check(!m.findByPlayer("a") && m.size() == 0, "查询不应创建房间");
}

void create()
{
    RoomManager m;
    check(m.createRoom("a") == Ok, "建房失败");
    auto a = m.findByPlayer("a");
    check(a && a->id() == 1 && a->size() == 1, "创建者绑定错误");
    expectSeat(*a, "a", 0);
    check(
        m.findRoom(a->id()) == a && m.findByCode(a->code()) == a,
        "房间索引不一致"
    );
    check(
        m.createRoom("a") == AlreadyInRoom && m.size() == 1,
        "重复建房"
    );
    check(m.createRoom("b") == Ok, "第二间房创建失败");
    auto b = m.findByPlayer("b");
    check(
        b && a->id() != b->id() && a->code() != b->code(),
        "房间 ID 或房码冲突"
    );
    for (auto r : {a, b})
        check(
            r->code().size() == 4 &&
                r->code().find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                ) == std::string::npos,
            "房间码须为四位大写字母或数字"
        );
}

void joinRoom()
{
    RoomManager m;
    check(
        m.joinRoom("x", "A123", JoinAs::Player) == RoomNotFound,
        "房码不存在"
    );
    check(
        m.createRoom("a") == Ok && m.createRoom("b") == Ok,
        "建房失败"
    );
    auto a = m.findByPlayer("a");
    auto b = m.findByPlayer("b");
    check(a && b, "建房未登记");
    check(
        m.joinRoom("b", a->code(), JoinAs::Spectator) ==
            AlreadyInRoom,
        "不能跨房观战"
    );
    check(
        m.findByPlayer("b") == b && !a->contains("b"),
        "拒绝后归属改变"
    );
    check(
        m.joinRoom("c", a->code(), JoinAs::Player) == Ok,
        "入房失败"
    );
    check(m.findByPlayer("c") == a, "入房索引缺失");
    check(
        m.joinRoom("d", a->code(), JoinAs::Player) == RoomFull,
        "应返回满员"
    );
    check(!m.findByPlayer("d"), "失败后存在残留索引");
    check(
        m.joinRoom("d", a->code(), JoinAs::Spectator) == Ok,
        "满员观战失败"
    );
    check(
        m.findByPlayer("d") == a &&
            m.createRoom("d") == AlreadyInRoom,
        "观众归属错误"
    );
}

void cleanup()
{
    RoomManager m;
    check(m.leaveRoom("unknown") == NotInRoom, "未知成员退出");
    check(
        m.createRoom("a") == Ok && m.createRoom("b") == Ok,
        "建房失败"
    );
    auto a = m.findByPlayer("a");
    check(a != nullptr, "创建者索引缺失");
    const auto id = a->id();
    const auto code = a->code();
    check(
        m.joinRoom("watch", code, JoinAs::Spectator) == Ok,
        "观战失败"
    );
    check(
        m.leaveRoom("a") == Ok && !m.findByPlayer("a"),
        "玩家索引残留"
    );
    check(
        m.size() == 2 && m.findByCode(code) == a &&
            m.findByPlayer("watch") == a,
        "还有观众时不能销毁"
    );
    check(m.leaveRoom("watch") == Ok, "最后一名观众退出失败");
    check(
        !m.findByCode(code) && !m.findRoom(id) &&
            !m.findByPlayer("watch"),
        "销毁后索引残留"
    );
    auto b = m.findByPlayer("b");
    check(m.size() == 1 && b, "误删其他房间");
    check(
        m.joinRoom("watch", code, JoinAs::Player) == RoomNotFound,
        "已销毁的房间仍然可以加入"
    );
    check(
        m.joinRoom("watch", b->code(), JoinAs::Player) == Ok,
        "原观众退出后不能换房参战"
    );
    expectSeat(*b, "watch", 1);
    check(
        m.leaveRoom("watch") == Ok &&
            m.leaveRoom("watch") == NotInRoom,
        "重复退出应被拒绝"
    );
    check(m.createRoom("a") == Ok, "离开后应能重新建房");
    auto next = m.findByPlayer("a");
    check(next && next->id() != id, "不能复用旧房间实例 ID");
}

void fourPlayers()
{
    RoomManager m;
    check(
        m.createRoom("none", 0) == InvalidCapacity && m.size() == 0,
        "zero capacity"
    );
    check(
        m.createRoom("host", 4) == Ok && m.createRoom("duo") == Ok,
        "create rooms"
    );
    const auto* four = m.findByPlayer("host");
    const auto* two = m.findByPlayer("duo");
    check(four && two, "room lookup");
    check(
        m.joinRoom("peer", two->code(), JoinAs::Player) == Ok &&
            two->isFull(),
        "duo default"
    );
    for (auto id : {"a", "b", "c"})
        check(
            m.joinRoom(id, four->code(), JoinAs::Player) == Ok,
            "join squad"
        );
    check(four->isFull(), "four players fill squad");
    check(
        m.joinRoom("d", four->code(), JoinAs::Player) == RoomFull,
        "fifth player"
    );
    check(
        m.joinRoom("viewer", four->code(), JoinAs::Spectator) == Ok,
        "spectator"
    );
    check(
        m.leaveRoom("c") == Ok && m.leaveRoom("a") == Ok,
        "leave seats 3 and 1"
    );
    check(
        m.joinRoom("d", four->code(), JoinAs::Player) == Ok,
        "reuse first gap"
    );
    check(
        m.joinRoom("e", four->code(), JoinAs::Player) == Ok,
        "reuse last gap"
    );
    expectSeat(*four, "host", 0);
    expectSeat(*four, "d", 1);
    expectSeat(*four, "b", 2);
    expectSeat(*four, "e", 3);
    check(four->isFull() && two->isFull(), "independent capacities");
}
} // namespace

int main(int argc, char** argv)
{
    struct Step
    {
        std::string_view id;
        const char* name;
        void (*run)();
    };
    const Step steps[] = {
        {"1", "findMember", lookup},
        {"2", "nextSeat", capacity},
        {"3", "join", join},
        {"4", "leave", leave},
        {"5", "indexes", indexes},
        {"6", "createRoom", create},
        {"7", "joinRoom", joinRoom},
        {"8", "leaveRoom", cleanup},
        {"9", "fourPlayers", fourPlayers}};

    bool matched = false;
    for (const auto& step : steps)
    {
        if (argc == 2 && step.id != argv[1])
            continue;
        if (argc > 2)
            break;
        matched = true;
        try
        {
            step.run();
            std::cout << "[PASS] " << step.id << " " << step.name
                      << '\n';
        }
        catch (const std::exception& e)
        {
            std::cerr << "[FAIL] " << step.id << " " << step.name
                      << " | " << e.what() << '\n';
            return 1;
        }
    }
    if (!matched)
    {
        std::cerr << "Usage: room_test [1-9]\n";
        return 2;
    }
}
