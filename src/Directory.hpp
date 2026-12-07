#pragma once
#include "RedisDirectory.hpp"
#include <boost/asio/associated_executor.hpp>
#include <boost/asio/async_result.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/asio/strand.hpp>
#include <atomic>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>

namespace gp
{
namespace net = boost::asio;
using Json = Room::Json;
using Clock = Room::Clock;
std::string field(const Json& msg, const char* key);
Json failure(const Json& msg, std::string code);

struct Slot
{
    Slot(net::io_context& io, std::string owner, std::string command, Mode mode);
    Slot(net::io_context& io, const Json& reservation);
    net::strand<net::io_context::executor_type> strand;
    const std::string id, code, owner, command, ticket;
    const Mode mode;
    Room room;
    enum State
    {
        reserved,
        activating,
        publishing,
        live,
        retired
    };
    std::atomic<State> state{reserved};
    Clock::time_point deadline;
};

class Directory
{
public:
    explicit Directory(net::io_context& io);
    const std::string boot;
    Json identity();
    std::string authenticate(const std::string& credential, std::string& error);
    Json route(const std::string& actor, const Json& msg);
    void enable_redis(unsigned short port, const std::string& node);
    void drain();
    bool draining() const { return draining_; }
    std::string websocket_path(const std::string& node) const;
    std::shared_ptr<Slot>
    lookup(const std::string& actor, const Json& msg, std::string& error);
    std::string publish(const Slot& slot) const;
    void sweep();
    bool submit_battles(const std::shared_ptr<Slot>& slot, const std::array<LaneTask, 2>& tasks);

    // Run bounded blocking directory work off the network and room executors.
    // Completion is always queued back to the caller's executor.
    template <typename Work, typename CompletionToken>
    auto async_control(Work work, CompletionToken&& token)
    {
        using Result = std::invoke_result_t<Work>;
        return net::async_initiate<CompletionToken, void(Result)>(
            [this, work = std::move(work)](auto completion) mutable
            {
                auto executor = net::get_associated_executor(completion);
                net::post(control_, [work = std::move(work),
                                     completion = std::move(completion), executor]() mutable
                {
                    auto result = work();
                    net::post(executor, [result = std::move(result),
                                         completion = std::move(completion)]() mutable
                    { completion(std::move(result)); });
                });
            }, token
        );
    }


private:
    net::io_context& io_;
    std::mutex lock_;
    std::mutex heartbeat_lock_;
    std::atomic<bool> draining_{false};
    std::unique_ptr<RedisDirectory> redis_;
    void sync_directory();
    struct Identity
    {
        std::string actor;
        Clock::time_point expiry;
    };
    std::map<std::string, Identity> identities_;
    std::map<std::string, std::shared_ptr<Slot>> slots_;
    // Destroy the workers before the state their tasks can access.
    static constexpr unsigned max_battle_jobs = 128;
    std::atomic<unsigned> battle_jobs_{0};
    net::thread_pool control_{2};
    net::thread_pool battles_{2};
};
} // namespace gp
