#include <utility>
#include "Directory.hpp"
#include "Session.hpp"
#include <boost/asio/awaitable.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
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
#include <algorithm>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace gp
{
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

struct Server
{
    explicit Server(net::io_context& io)
        : directory(io)
        , sweep_timer(io)
    {
    }
    Directory directory;
    net::steady_timer sweep_timer;
    std::string address = "127.0.0.1", node = "node-a", public_host, page;
    unsigned short port = 8080;
    std::shared_ptr<int> connections = std::make_shared<int>(0);

    void sweep()
    {
        sweep_timer.expires_after(1s);
        sweep_timer.async_wait(
            [this](beast::error_code ec)
            {
                if (!ec)
                {
                    directory.async_control(
                        [this] { directory.sweep(); return true; },
                        net::bind_executor(sweep_timer.get_executor(), [this](bool) { sweep(); })
                    );
                }
            }
        );
    }
    bool allowed(const Request& req) const
    {
        const std::string host(req[http::field::host]);
        const std::string origin(req[http::field::origin]);
        const auto suffix = ":" + std::to_string(port);
        return (origin.empty() || origin == "http://" + host) &&
               (host == address + suffix ||
                host == "localhost" + suffix ||
                host == "127.0.0.1" + suffix ||
                (!public_host.empty() && host == public_host));
    }

    net::awaitable<void>
    serve(tcp::socket socket, std::shared_ptr<void> connection)
    {
        beast::tcp_stream stream(std::move(socket));
        beast::flat_buffer buffer;
        http::request_parser<http::string_body> parser;
        parser.body_limit(8192);
        beast::error_code ec;
        auto token = net::redirect_error(net::use_awaitable, ec);
        stream.expires_after(5s);
        co_await http::async_read(stream, buffer, parser, token);
        if (ec)
            co_return;
        auto& req = parser.get();
        const auto path = req.target();
        http::response<http::string_body> res{
            http::status::ok,
            req.version()};
        res.keep_alive(false);
        res.set(http::field::content_type, "application/json");
        res.set(http::field::cache_control, "no-store");
        Json data;
        if (path == "/health" && req.method() == http::verb::get)
        {
            data = {{"status", "ok"}};
        }
        else if (!allowed(req))
        {
            res.result(http::status::forbidden);
            data = failure({}, "forbidden");
        }
        else if (path == directory.websocket_path(node) && beast::websocket::is_upgrade(req))
        {
            upgrade(
                stream.release_socket(),
                parser.release(),
                directory,
                std::move(connection)
            );
            co_return;
        }
        else if (path == "/" && req.method() == http::verb::get && !page.empty())
        {
            res.set(
                http::field::content_type,
                "text/html; charset=utf-8"
            );
            res.body() = page;
        }
        else if (path == "/healthz" && req.method() == http::verb::get)
        {
            data = {
                {"status", "ok"},
                {"node_id", node},
                {"boot_id", directory.boot},
                {"draining", directory.draining()}};
        }
        else if (path == "/identity" && req.method() == http::verb::post)
        {
            data = co_await directory.async_control(
                [this] { return directory.identity(); }, net::use_awaitable
            );
            if (data.contains("op"))
                res.result(field(data, "code") == "busy" ? http::status::too_many_requests
                                                           : http::status::service_unavailable);
        }
        else if (path == "/route" && req.method() == http::verb::post)
        {
            const std::string authorization(
                req[http::field::authorization]
            );
            auto msg = Json::parse(req.body(), nullptr, false);
            if (!msg.is_object())
            {
                res.result(http::status::bad_request);
                data = failure({}, "bad_message");
            }
            else
            {
                data = co_await directory.async_control(
                    [this, &authorization, &msg]
                    {
                        std::string error = "unauthorized";
                        auto actor = authorization.starts_with("Bearer ")
                                         ? directory.authenticate(authorization.substr(7), error)
                                         : "";
                        return actor.empty() ? failure(msg, std::move(error))
                                             : directory.route(actor, msg);
                    }, net::use_awaitable
                );
                if (data.contains("op"))
                {
                    const auto code = field(data, "code");
                    if (code == "no_node" || code == "directory_unavailable")
                        res.result(http::status::service_unavailable);
                    else if (code == "unauthorized")
                        res.result(http::status::unauthorized);
                    else
                        res.result(http::status::bad_request);
                }
            }
        }
        else if (path == "/health" || path == "/healthz" || path == "/identity" || path == "/route")
        {
            res.result(http::status::method_not_allowed);
            res.set(
                http::field::allow,
                path == "/identity" || path == "/route" ? "POST"
                                                        : "GET"
            );
            data = {{"error", "method not allowed"}};
        }
        else
        {
            res.result(http::status::not_found);
            data = {{"error", "not found"}};
        }
        if (!data.is_null())
            res.body() = data.dump();
        res.prepare_payload();
        stream.expires_after(5s);
        co_await http::async_write(stream, res, token);
        if (!ec &&
            stream.socket().shutdown(tcp::socket::shutdown_send, ec))
            std::cerr << "shutdown: " << ec.message() << '\n';
    }

    net::awaitable<void>
    listen(net::io_context& io, tcp::acceptor& acceptor)
    {
        for (;;)
        {
            auto socket = co_await acceptor.async_accept(
                net::make_strand(io),
                net::use_awaitable
            );
            if (connections.use_count() > 256)
                continue;
            auto executor = socket.get_executor();
            net::co_spawn(
                executor,
                serve(std::move(socket), connections),
                net::detached
            );
        }
    }
};
} // namespace gp

int main(int argc, char** argv)
{
    namespace net = boost::asio;
    try
    {
        net::io_context io;
        gp::Server server(io);
        unsigned short redis_port = 0;
        for (int i = 1; i < argc; i += 2)
        {
            if (i + 1 == argc)
                throw std::invalid_argument("missing option value");
            std::string key = argv[i], value = argv[i + 1];
            if (key == "--listen")
                server.address = value;
            else if (key == "--node-id" && !value.empty())
                server.node = value;
            else if (key == "--public-host" && !value.empty())
                server.public_host = value;
            else if (key == "--port" || key == "--redis-port")
            {
                auto& port = key == "--port" ? server.port : redis_port;
                auto end = value.data() + value.size();
                auto parsed = std::from_chars(
                    value.data(),
                    end,
                    port
                );
                if (parsed.ec != std::errc{} || parsed.ptr != end || port == 0)
                    throw std::invalid_argument("invalid port");
            }
            else
                throw std::invalid_argument("unknown option: " + key);
        }
        if (server.node.size() > 32 ||
            !std::all_of(server.node.begin(), server.node.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            }))
            throw std::invalid_argument("invalid node ID");
        auto root = std::filesystem::canonical("/proc/self/exe")
                        .parent_path();
        std::ifstream input(root / "index.html");
        if (input)
            server.page.assign(
                std::istreambuf_iterator<char>(input),
                {}
            );
        gp::tcp::acceptor acceptor(
            io,
            {net::ip::make_address_v4(server.address), server.port}
        );
        if (redis_port)
            server.directory.enable_redis(redis_port, server.node);
        net::signal_set drain(io, SIGUSR1);
        drain.async_wait([&server](auto error, int) {
            if (!error)
                server.directory.async_control(
                    [&server] { server.directory.drain(); return true; },
                    net::bind_executor(server.sweep_timer.get_executor(), [](bool) {})
                );
        });
        net::signal_set signals(io, SIGINT, SIGTERM);
        signals.async_wait([&io](auto, int) { io.stop(); });
        server.sweep();
        std::exception_ptr fatal;
        net::co_spawn(
            io,
            server.listen(io, acceptor),
            [&](std::exception_ptr error)
            {
                fatal = error;
                io.stop();
            }
        );
        std::cout << "RoomService " << server.node << " http://"
                  << server.address << ":" << server.port
                  << std::endl;
        std::jthread worker([&] { io.run(); });
        io.run();
        worker.join();
        if (fatal)
            std::rethrow_exception(fatal);
    }
    catch (const std::exception& error)
    {
        std::cerr << "RoomService: " << error.what() << '\n';
        return 1;
    }
}
