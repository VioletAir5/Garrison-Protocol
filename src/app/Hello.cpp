#include <sys/random.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <stdexcept>
#include <string>

#include "app/Routes.hpp"
#include "session/SessionManager.hpp"

namespace app
{
namespace
{
// Linux / WSL. Never fall back to predictable IDs on entropy errors.
std::string randomHex(std::size_t bytes)
{
    std::string data(bytes, char{});
    std::size_t done = 0;
    while (done < bytes)
    {
        const auto n = ::getrandom(
            data.data() + done,
            bytes - done,
            0
        );
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw std::runtime_error("random source unavailable");
        done += n;
    }

    constexpr char hex[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(2 * bytes);
    for (unsigned char byte : data)
    {
        encoded += hex[byte >> 4];
        encoded += hex[byte & 15];
    }
    return encoded;
}
} // namespace

Handler makeHelloHandler(session::SessionManager& sessions)
{
    return [&sessions](MessageContext& ctx)
    {
        using namespace std::chrono;
        const auto& fields = ctx.message().fields;
        if (!ctx.session().playerId.empty())
            return ctx.abortWithError(
                "BAD_MSG",
                "already authenticated"
            );

        // We cannot verify room ownership or arbitrate claims yet.
        if (fields.contains("claimAt") ||
            (fields.contains("gp") &&
             fields.at("gp").contains("roomId")))
            return ctx.abortWithError(
                "BAD_MSG",
                "unsupported hello option"
            );

        auto connection = ctx.session().connection.lock();
        if (!connection)
            return ctx.abortWithError(
                "INTERNAL",
                "connection unavailable"
            );

        const bool resumed = fields.contains("token");
        session::SessionManager::Player player;
        if (resumed)
        {
            player = sessions.resume(
                fields.at("token").get_ref<const std::string&>(),
                connection,
                session::PlayerSession::Clock::now(),
                fields.value("noReplace", false)
            );
            if (!player)
                return ctx.abortWithError(
                    "BAD_MSG",
                    "resume rejected"
                );
        }
        else
        {
            player = sessions.create(
                randomHex(16),
                fields.at("name").get<std::string>(),
                randomHex(32)
            );
            if (!player)
                return ctx.abortWithError(
                    "INTERNAL",
                    "identity unavailable"
                );
            (void)player->bind(connection);
        }

        auto caps = nlohmann::json::array();
        if (fields.contains("gp") && fields.at("gp").contains("caps"))
        {
            const auto& requested = fields.at("gp").at("caps");
            if (std::find(
                    requested.begin(),
                    requested.end(),
                    "cmd.v1"
                ) != requested.end())
                caps.push_back("cmd.v1");
        }
        ctx.bindPlayer(
            player,
            caps.empty() ? protocol::CommandPolicy::Legacy
                         : protocol::CommandPolicy::Required
        );
        const auto now = system_clock::now().time_since_epoch();
        ctx.reply(
            {{"t", "welcome"},
             {"version", 1},
             {"playerId", player->playerId()},
             {"name", player->name()},
             {"token", player->token()},
             {"serverNow", duration_cast<milliseconds>(now).count()},
             {"resumed", resumed},
             {"gp", {{"caps", caps}}}}
        );
    };
}
} // namespace app
