#include <sys/random.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <stdexcept>
#include <string>

#include "app/RoomState.hpp"
#include "app/Routes.hpp"
#include "room/RoomManager.hpp"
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

Handler makeHelloHandler(
    session::SessionManager& sessions, const room::RoomManager& rooms
)
{
    return [&sessions, &rooms](MessageContext& ctx)
    {
        using namespace std::chrono;
        const auto& fields = ctx.message().fields;
        if (!ctx.session().playerId.empty())
            return ctx.abortWithError(
                "BAD_MSG",
                "already authenticated"
            );

        if (fields.contains("claimAt"))
            return ctx.abortWithError(
                "BAD_MSG",
                "unsupported hello option"
            );

        session::Capabilities binding;
        auto caps = nlohmann::json::array();
        if (fields.contains("gp") && fields.at("gp").contains("caps"))
        {
            const auto& requested = fields.at("gp").at("caps");
            auto negotiate = [&](const char* key)
            {
                if (std::find(
                        requested.begin(),
                        requested.end(),
                        key
                    ) == requested.end())
                    return false;
                caps.push_back(key);
                return true;
            };
            binding.commands = negotiate("cmd.v1");
            binding.view = negotiate("view.v1");
            binding.garrison = binding.view && binding.commands &&
                               negotiate("garrison.v1");
        }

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
            const auto& token = fields.at("token")
                                    .get_ref<const std::string&>();
            // Check the target and mode before replacing a live
            // binding.
            const auto prior = sessions.findByToken(token);
            const auto* room = prior ? rooms.findByPlayer(
                                           prior->playerId()
                                       )
                                     : nullptr;
            if (room && room->match() && !binding.garrison)
                return ctx.abortWithError(
                    "BAD_MSG",
                    "garrison.v1 required"
                );
            if (fields.contains("gp") &&
                fields.at("gp").contains("roomId"))
            {
                if (!binding.view || !room ||
                    fields.at("gp").at("roomId") != instanceId(*room))
                    return ctx.abortWithError(
                        "BAD_MSG",
                        "resume rejected"
                    );
            }
            player = sessions.resume(
                token,
                connection,
                session::PlayerSession::Clock::now(),
                fields.value("noReplace", false),
                binding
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
            (void)player->bind(connection, binding);
        }

        ctx.bindPlayer(player);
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
