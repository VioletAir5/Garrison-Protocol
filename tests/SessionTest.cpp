#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

#include <boost/asio/io_context.hpp>

#include "net/WebSocketSession.hpp"

#include "session/SessionManager.hpp"

namespace
{
using namespace std::chrono_literals;
using session::PlayerSession;
using session::SessionManager;

void check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

// 无需端口。每一步都使用全新的对象和固定起点。
struct Fixture
{
    net::io_context io;
    PlayerSession::TimePoint now{100s};
    PlayerSession player{"p1", "甲", "test-token-1"};
    SessionManager manager;

    PlayerSession::Connection socket()
    {
        return std::make_shared<WebSocketSession>(beast::tcp_stream(io
        ));
    }

    void bind()
    {
        auto a = socket();
        auto b = socket();
        check(
            player.epoch() == 0 && !player.connection(),
            "初始状态错误"
        );
        const auto first = player.bind(a);
        check(first == 1, "第一次绑定应返回 1");
        check(player.epoch() == first, "对象里没有保存返回的代次");
        check(player.connection() == a, "绑定后找不到连接 A");
        const auto second = player.bind(b);
        check(
            second == 2 && player.epoch() == second,
            "第二次绑定应返回并保存 2"
        );
        check(player.connection() == b, "未切换到连接 B");
        check(!player.disconnectedAt(), "在线时不应有离线时间");
        b.reset();
        check(!player.connection(), "玩家不应延长连接的生命周期");
    }

    void current()
    {
        check(!player.isCurrent(0), "未绑定时不能接受命令");
        auto a = socket();
        auto b = socket();
        auto first = player.bind(a);
        check(player.isCurrent(first), "A 的命令应有效");
        auto second = player.bind(b);
        check(!player.isCurrent(first), "旧连接仍能发命令");
        check(player.isCurrent(second), "新连接无法发命令");
        b.reset();
        check(
            !player.isCurrent(second),
            "连接已销毁，不能再接受命令"
        );
    }

    void disconnect()
    {
        check(!player.disconnect(0, now), "未绑定不能记录断线");
        auto a = socket();
        auto b = socket();
        auto first = player.bind(a);
        auto second = player.bind(b);
        check(!player.disconnect(first, now), "误接受 A 的迟到关闭");
        check(
            player.connection() == b && player.isCurrent(second) &&
                !player.disconnectedAt(),
            "迟到关闭影响了 B"
        );
        check(player.disconnect(second, now), "应接受 B 的关闭");
        check(
            !player.connection() && !player.isCurrent(second),
            "离线后绑定未清除"
        );
        check(
            !player.disconnect(second, now + 10s),
            "重复关闭应忽略"
        );
        check(
            player.disconnectedAt() == now,
            "重复关闭延长了离线时间"
        );
        auto third = player.bind(a);
        check(
            third > second && !player.disconnectedAt(),
            "恢复后仍有旧状态"
        );
        a.reset();
        check(
            player.disconnect(third, now + 20s),
            "弱引用已失效时仍要记录关闭"
        );
        check(player.disconnectedAt() == now + 20s, "未记录关闭时间");
    }

    void expiry()
    {
        auto a = socket();
        auto epoch = player.bind(a);
        check(!player.expired(now + 1h), "在线会话不能过期");
        check(player.disconnect(epoch, now), "断线失败");
        check(!player.expired(now + 59999ms), "提前过期");
        check(player.expired(now + 60s), "60 秒截止点应过期");
        check(player.expired(now + 61s), "超过截止点仍未过期");
        auto b = socket();
        auto next = player.bind(b);
        check(
            next > epoch && !player.expired(now + 1h),
            "重新绑定未清离线时间"
        );
    }

    void indexes()
    {
        auto a = manager.create("p1", "同名", "t1");
        auto b = manager.create("p2", "同名", "t2");
        check(a && b && a != b, "同名不同身份应该共存");
        check(
            a->playerId() == "p1" && a->token() == "t1" &&
                a->name() == "同名",
            "身份字段错误"
        );
        check(!manager.create("p1", "乙", "t3"), "重复 ID 应拒绝");
        check(!manager.create("p3", "丙", "t2"), "重复 token 应拒绝");
        check(
            !manager.findById("p3") && !manager.findByToken("t3"),
            "失败留下部分索引"
        );
        check(
            manager.findById("p1") == a &&
                manager.findByToken("t2") == b,
            "索引指向错误"
        );
        std::weak_ptr<PlayerSession> weak = a;
        a.reset();
        check(
            !weak.expired() &&
                manager.findByToken("t1") == weak.lock(),
            "管理器应持有玩家"
        );
    }

    void resume()
    {
        auto p = manager.create("p1", "甲", "t1");
        check(p != nullptr, "创建失败");
        auto a = socket();
        auto b = socket();
        auto epoch = p->bind(a);
        check(!manager.resume("t1", {}, now), "空连接不应接管身份");
        check(!manager.resume("bad", b, now), "错误凭证恢复成功");
        check(
            !manager.resume("t1", b, now, true),
            "noReplace 没保护在线连接"
        );
        check(
            p->connection() == a && p->isCurrent(epoch),
            "失败后旧绑定丢失"
        );
        check(
            manager.resume("t1", b, now) == p && p->connection() == b,
            "接管失败"
        );
        check(!p->disconnect(epoch, now), "迟到关闭误伤新连接");
        check(p->disconnect(p->epoch(), now), "断线失败");
        check(
            manager.resume("t1", a, now + 59999ms, true) == p &&
                p->connection() == a,
            "保留期内恢复失败"
        );
        check(p->disconnect(p->epoch(), now + 60s), "再次断线失败");
        check(
            !manager.resume("t1", b, now + 120s),
            "未清理的过期会话不能恢复"
        );
    }

    void streams()
    {
        auto a = socket();
        auto b = socket();
        const auto legacy = player.bind(a);
        check(!player.beginViewStream("r1", legacy), "legacy stream");

        const session::Capabilities caps{.view = true};
        const auto first = player.bind(a, caps);
        auto* stream = player.beginViewStream("r1", first);
        check(stream && stream->nextSeq() == 1, "initial seq");
        const auto original = stream->id();
        check(!player.viewStream("r2", first), "wrong room");
        stream->commit(1);
        bool rejected = false;
        try
        {
            stream->commit(1);
        }
        catch (const std::logic_error&)
        {
            rejected = true;
        }
        check(rejected && stream->nextSeq() == 2, "duplicate commit");
        stream = player.beginViewStream("r1", first);
        check(
            stream && stream->nextSeq() == 1 &&
                stream->id() != original,
            "resync kept the stream"
        );
        const auto refresh = stream->id();

        const auto second = player.bind(b, caps);
        check(
            !player.viewStream("r1", second) &&
                !player.beginViewStream("r1", first),
            "takeover reused stream"
        );
        stream = player.beginViewStream("r1", second);
        check(stream && stream->id() != refresh, "reused stream id");
        player.endViewStream(first);
        check(
            !player.disconnect(first, now) &&
                player.viewStream("r1", second) == stream,
            "stale cleanup"
        );
        player.endViewStream(second);
        check(!player.viewStream("r1", second), "leave kept stream");
        check(
            player.beginViewStream("r2", second) &&
                player.disconnect(second, now) &&
                !player.viewStream("r2", second) &&
                !player.capabilities().view,
            "offline stream"
        );
    }

    void receipts()
    {
        int runs = 0;
        auto action = [&]()
        {
            ++runs;
            return session::Receipt{.roomId = "r1"};
        };
        auto& cache = player.receipts();
        for (std::size_t i = 0; i < 1024; ++i)
            check(
                cache.run(std::to_string(i), "create", now, action)
                        .roomId == "r1",
                "premature limit"
            );
        check(
            cache.run("new", "join", now, action).code == "RATE",
            "full cache must reject new writes"
        );
        check(
            cache.run("0", "leave", now, action).reason ==
                "COMMAND_CONFLICT",
            "same id with different intent"
        );
        check(
            cache.run("0", "create", now + 119s, action).roomId ==
                    "r1" &&
                runs == 1024,
            "retry executed twice"
        );
        check(
            cache.run("new", "join", now + 120s, action).roomId ==
                    "r1" &&
                runs == 1025,
            "expired entries not reclaimed"
        );
        check(
            cache.run("new", "create", now + 240s, action).roomId ==
                    "r1" &&
                runs == 1026,
            "expired id still reserved"
        );
    }

    void cleanup()
    {
        auto a = socket();
        auto b = socket();
        auto p = manager.create("p1", "甲", "t1");
        auto q = manager.create("p2", "乙", "t2");
        check(p && q, "创建失败");
        auto live = q->bind(b);
        auto old = p->bind(a);
        check(p->disconnect(old, now), "断线失败");
        std::size_t notifications = 0;
        auto onExpire = [&](const std::string& id)
        {
            check(id == "p1", "过期通知传错玩家");
            ++notifications;
        };
        check(
            manager.cleanupExpired(now + 59s, onExpire) == 0 &&
                notifications == 0,
            "提前清理"
        );
        check(
            manager.cleanupExpired(now + 60s, onExpire) == 1 &&
                notifications == 1,
            "截止点未移除过期会话"
        );
        check(
            !manager.findByToken("t1") && !manager.findById("p1"),
            "过期索引残留"
        );
        check(
            manager.findByToken("t2") == q && q->isCurrent(live),
            "清理误伤在线玩家"
        );
        check(
            manager.cleanupExpired(now + 61s, onExpire) == 0 &&
                notifications == 1,
            "重复移除"
        );
    }
};
} // namespace

int main(int argc, char** argv)
{
    struct Step
    {
        std::string_view id;
        const char* title;
        void (Fixture::*run)();
    };
    const Step steps[] = {
        {"1", "bind", &Fixture::bind},
        {"2", "isCurrent", &Fixture::current},
        {"3", "disconnect", &Fixture::disconnect},
        {"4", "expired", &Fixture::expiry},
        {"5", "indexes", &Fixture::indexes},
        {"6", "resume", &Fixture::resume},
        {"7", "cleanupExpired", &Fixture::cleanup},
        {"8", "receipts", &Fixture::receipts},
        {"9", "streams", &Fixture::streams}};
    bool matched = false;
    for (const auto& step : steps)
    {
        if (argc > 1 && step.id != argv[1])
            continue;
        matched = true;
        try
        {
            Fixture fixture;
            (fixture.*step.run)();
            std::cout << "[PASS] " << step.id << " " << step.title
                      << '\n';
        }
        catch (const std::exception& error)
        {
            std::cerr << "[FAIL] " << step.id << " " << step.title
                      << " | " << error.what() << '\n';
            return 1;
        }
    }
    if (!matched)
    {
        std::cerr << "Usage: session_test [1-9]\n";
        return 2;
    }
}
