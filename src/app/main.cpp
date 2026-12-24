#include "app/Routes.hpp"
#include "app/RoomBroadcaster.hpp"
#include "net/WebSocketSession.hpp"
#include "room/RoomManager.hpp"
#include "session/SessionManager.hpp"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <utility> // std::exchange is used by Boost.Asio 1.74.

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/error.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/status.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/verb.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/websocket/rfc6455.hpp>
#include <boost/system/error_code.hpp>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = net::ip::tcp;

net::awaitable<void> serve(
    tcp::socket socket, const app::MessageRouter& router,
    const app::RoomRoutes& roomRoutes
)
{
    beast::tcp_stream stream(std::move(socket));
    beast::flat_buffer buffer;
    http::request_parser<http::string_body> parser;
    parser.body_limit(8192);

    beast::error_code ec;
    auto token = net::redirect_error(net::use_awaitable, ec);
    stream.expires_after(std::chrono::seconds(5));
    co_await http::async_read(stream, buffer, parser, token);
    if (ec)
    {
        co_return;
    }

    const auto& request = parser.get();
    if (request.target() == "/ws" && websocket::is_upgrade(request))
    {
        if (buffer.size() != 0)
        {
            co_return;
        }

        auto session = std::make_shared<WebSocketSession>(
            std::move(stream)
        );
        app::SessionContext context;
        context.connection = session;
        try
        {
            co_await session->run(
                parser.release(),
                [&router, &context](std::string_view text)
                {
                    return router.route(text, context);
                }
            );
        }
        catch (const std::exception& error)
        {
            spdlog::warn("WebSocket: {}", error.what());
        }
        roomRoutes.disconnect(context);
        co_return;
    }

    http::response<http::string_body> response;
    response.version(request.version());
    response.keep_alive(false);
    response.set(http::field::content_type, "application/json");
    if (request.target() != "/health")
    {
        response.result(http::status::not_found);
        response.body() = R"({"error":"not found"})";
    }
    else if (request.method() != http::verb::get)
    {
        response.result(http::status::method_not_allowed);
        response.set(http::field::allow, "GET");
        response.body() = R"({"error":"method not allowed"})";
    }
    else
    {
        response.result(http::status::ok);
        response.body() = R"({"status":"ok"})";
    }
    response.prepare_payload();

    stream.expires_after(std::chrono::seconds(5));
    co_await http::async_write(stream, response, token);
    if (ec)
    {
        co_return;
    }

    if (stream.socket().shutdown(tcp::socket::shutdown_send, ec))
    {
        spdlog::warn("RoomService: shutdown: {}", ec.message());
    }
}

net::awaitable<void> listen(
    tcp::acceptor& acceptor, const app::MessageRouter& router,
    const app::RoomRoutes& roomRoutes
)
{
    for (;;)
    {
        auto socket = co_await acceptor.async_accept(
            net::use_awaitable
        );

        boost::system::error_code peer_ec;
        auto peer = socket.remote_endpoint(peer_ec);
        const auto peer_ip = peer_ec ? "<unknown>"
                                     : peer.address().to_string();
        const auto peer_port = peer_ec ? 0 : peer.port();

        net::co_spawn(
            acceptor.get_executor(),
            serve(std::move(socket), router, roomRoutes),
            net::detached
        );
    }
}

net::awaitable<void> cleanupSessions(
    const app::RoomRoutes& roomRoutes
)
{
    net::steady_timer timer(co_await net::this_coro::executor);
    for (;;)
    {
        timer.expires_after(std::chrono::seconds(5));
        co_await timer.async_wait(net::use_awaitable);
        roomRoutes.cleanupExpired(session::PlayerSession::Clock::now());
    }
}

int main()
{
    try
    {
        // Keep startup on stdout and runtime diagnostics on stderr.
        spdlog::set_default_logger(spdlog::stderr_color_mt("room_service"));
        const auto startup = spdlog::stdout_color_mt("startup");
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [tid %t] %v");

        const auto* log = std::getenv("GARRISON_LOG_MESSAGES");
        // Sessions, routing and cleanup all run on this one io thread.
        session::SessionManager sessions;
        room::RoomManager rooms;
        const auto* setting = std::getenv("GARRISON_ROOM_CAPACITY");
        const std::string_view capacity = setting ? setting : "2";
        if (capacity != "2" && capacity != "4")
        {
            spdlog::error("GARRISON_ROOM_CAPACITY must be 2 or 4");
            return 1;
        }
        const app::RoomBroadcaster broadcaster(
            sessions, &WebSocketSession::tryEnqueue
        );
        const app::RoomRoutes roomRoutes(sessions, rooms, broadcaster);
        const auto router = app::makeRouter(
            roomRoutes.handlers(capacity == "4" ? 4 : 2),
            log && std::string_view(log) == "1"
        );
        unsigned short port = 8080;
        if (const auto* value = std::getenv("GARRISON_PORT"))
        {
            const auto* end = value + std::string_view(value).size();
            const auto [ptr, ec] = std::from_chars(value, end, port);
            if (ec != std::errc{} || ptr != end || !port)
            {
                spdlog::error("GARRISON_PORT must be 1..65535");
                return 1;
            }
        }
        net::io_context io;
        tcp::acceptor acceptor(
            io,
            {net::ip::address_v4::loopback(), port}
        );
        startup->info("Listening on http://127.0.0.1:{}/health", port);
        startup->info("WebSocket: ws://127.0.0.1:{}/ws", port);
        net::co_spawn(
            io,
            listen(acceptor, router, roomRoutes),
            [](std::exception_ptr error)
            {
                if (error)
                {
                    std::rethrow_exception(error);
                }
            }
        );
        net::co_spawn(io, cleanupSessions(roomRoutes), net::detached);
        io.run();
    }
    catch (const std::exception& error)
    {
        spdlog::error("RoomService: {}", error.what());
        return 1;
    }
}
