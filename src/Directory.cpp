#include "Directory.hpp"
#include <boost/asio/post.hpp>
#include <openssl/rand.h>
#include <algorithm>
#include <stdexcept>

namespace gp
{
using namespace std::chrono_literals;

static std::string random_id(int bytes = 16)
{
    unsigned char data[32];
    if (RAND_bytes(data, bytes) != 1)
        throw std::runtime_error(
            "Failed to generate a secure identifier"
        );
    constexpr char digits[] = "0123456789ABCDEF";
    std::string value;
    for (int i = 0; i < bytes; ++i)
    {
        value += digits[data[i] >> 4];
        value += digits[data[i] & 15];
    }
    return value;
}

std::string field(const Json& msg, const char* key)
{
    auto it = msg.find(key);
    return it != msg.end() && it->is_string() ? it->get<std::string>()
                                              : "";
}

Json failure(const Json& msg, std::string code)
{
    return {
        {"op", "error"},
        {"request_id", field(msg, "request_id")},
        {"code", code},
        {"retryable", code == "busy" || code == "not_ready"}};
}

Slot::Slot(net::io_context& io, std::string creator, std::string cid)
    : strand(net::make_strand(io))
    , id(random_id())
    , code(random_id(3))
    , owner(std::move(creator))
    , command(std::move(cid))
    , ticket(random_id())
    , room(id, code)
    , deadline(Clock::now() + 30s)
{
}

Directory::Directory(net::io_context& io)
    : boot(random_id())
    , io_(io)
{
}

Json Directory::identity()
{
    std::lock_guard guard(lock_);
    if (identities_.size() >= 4096)
        return failure({}, "busy");
    auto token = random_id(32);
    auto actor = random_id();
    identities_.emplace(token, Identity{actor, Clock::now() + 2h});
    return {{"actor", actor}, {"credential", token}};
}

std::string Directory::authenticate(const std::string& token)
{
    std::lock_guard guard(lock_);
    auto it = identities_.find(token);
    if (it == identities_.end() || it->second.expiry <= Clock::now())
        return {};
    return it->second.actor;
}

Json Directory::route(const std::string& actor, const Json& msg)
{
    const auto intent = field(msg, "intent");
    const auto cid = field(msg, "command_id");
    const auto rid = field(msg, "request_id");
    if (rid.empty() || rid.size() > 128)
        return failure(msg, "bad_message");
    std::lock_guard guard(lock_);
    std::shared_ptr<Slot> slot;
    if (intent == "create")
    {
        if (cid.empty() || cid.size() > 128)
            return failure(msg, "bad_message");
        for (auto& [id, s] : slots_)
            if (s->owner == actor && s->command == cid)
                slot = s;
        if (!slot)
        {
            if (slots_.size() >= 256 ||
                std::count_if(
                    slots_.begin(),
                    slots_.end(),
                    [](const auto& entry)
                    { return entry.second->state != Slot::retired; }
                ) >= 64)
                return failure(msg, "busy");
            do
            {
                slot = std::make_shared<Slot>(io_, actor, cid);
            } while (slots_.contains(slot->id) ||
                     std::any_of(
                         slots_.begin(),
                         slots_.end(),
                         [&](const auto& item)
                         { return item.second->code == slot->code; }
                     ));
            slots_.emplace(slot->id, slot);
        }
    }
    else if (intent == "resume")
    {
        auto it = slots_.find(field(msg, "room_id"));
        if (it != slots_.end())
            slot = it->second;
    }
    else if (intent == "join" || intent == "watch")
    {
        const auto code = field(msg, "code");
        for (auto& [id, s] : slots_)
            if (s->code == code)
                slot = s;
    }
    else
        return failure(msg, "bad_message");
    if (!slot || slot->state == Slot::retired)
        return failure(msg, "room_gone");
    if (intent != "create" && slot->state != Slot::live)
        return failure(msg, "not_ready");
    if (slot->state == Slot::reserved &&
        Clock::now() >= slot->deadline)
        return failure(msg, "create_expired");
    Json reply = {
        {"request_id", rid},
        {"room_id", slot->id},
        {"code", slot->code},
        {"ws_path", "/ws"}};
    if (intent == "create")
        reply["reservation"] = slot->ticket;
    return reply;
}

std::shared_ptr<Slot>
Directory::lookup(const std::string& actor, const Json& msg)
{
    std::lock_guard guard(lock_);
    if (field(msg, "op") == "create")
    {
        for (auto& [id, s] : slots_)
        {
            if (s->ticket != field(msg, "reservation") ||
                s->owner != actor ||
                s->command != field(msg, "command_id"))
                continue;
            if (s->state == Slot::retired)
                return {};
            if (s->state == Slot::reserved)
            {
                if (Clock::now() >= s->deadline)
                    return {};
                if (msg.contains("room_id") &&
                    field(msg, "room_id") != id)
                    return {};
                s->deadline = Clock::time_point::max();
                s->state = Slot::activating;
            }
            return s;
        }
        return {};
    }
    auto it = slots_.find(field(msg, "room_id"));
    if (it == slots_.end())
        return {};
    if (it->second->state == Slot::live ||
        field(msg, "op") == "leave")
        return it->second;
    return {};
}

void Directory::sweep()
{
    std::lock_guard guard(lock_);
    const auto now = Clock::now();
    std::erase_if(
        identities_,
        [now](const auto& item) { return item.second.expiry <= now; }
    );
    std::erase_if(
        slots_,
        [now](const auto& item)
        {
            auto s = item.second;
            if (s->state == Slot::retired &&
                s->deadline != Clock::time_point::max())
                return now >= s->deadline;
            if (s->state == Slot::reserved && now >= s->deadline)
            {
                s->state = Slot::retired;
                s->deadline = now + 120s;
            }
            else if (s->state == Slot::live)
            {
                s->deadline = Clock::time_point::max();
                net::post(
                    s->strand,
                    [s]
                    {
                        s->room.expire();
                        if (s->room.closed())
                            s->state = Slot::retired;
                    }
                );
            }
            else if (s->state == Slot::retired)
                s->deadline = now + 120s;
            return false;
        }
    );
}
} // namespace gp
