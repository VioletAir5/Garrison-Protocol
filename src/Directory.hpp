#pragma once
#include "room/Room.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/strand.hpp>
#include <atomic>
#include <mutex>

namespace gp
{
namespace net = boost::asio;
using Json = Room::Json;
using Clock = Room::Clock;
std::string field(const Json& msg, const char* key);
Json failure(const Json& msg, std::string code);

struct Slot
{
    Slot(net::io_context& io, std::string owner, std::string command);
    net::strand<net::io_context::executor_type> strand;
    const std::string id, code, owner, command, ticket;
    Room room;
    enum State
    {
        reserved,
        activating,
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
    std::string authenticate(const std::string& credential);
    Json route(const std::string& actor, const Json& msg);
    std::shared_ptr<Slot>
    lookup(const std::string& actor, const Json& msg);
    void sweep();

private:
    net::io_context& io_;
    std::mutex lock_;
    struct Identity
    {
        std::string actor;
        Clock::time_point expiry;
    };
    std::map<std::string, Identity> identities_;
    std::map<std::string, std::shared_ptr<Slot>> slots_;
};
} // namespace gp
