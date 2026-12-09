#include <chrono>
#include <exception>
#include <iostream>
#include <utility> // std::exchange is used by Boost.Asio 1.74.

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/error.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/role.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/status.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/verb.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/error.hpp>
#include <boost/beast/websocket/impl/rfc6455.hpp>
#include <boost/beast/websocket/stream.hpp>
#include <boost/beast/websocket/stream_base.hpp>
#include <boost/system/error_code.hpp>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = net::ip::tcp;

net::awaitable<void> webSocketServe(
    beast::tcp_stream&& stream,
    http::request<http::string_body> request
)
{
    stream.expires_never();

    websocket::stream<beast::tcp_stream> ws(std::move(stream));

    ws.set_option(websocket::stream_base::timeout::suggested(
        beast::role_type::server
    ));

    ws.read_message_max(16 * 1024);

    beast::error_code ec;
    auto token = net::redirect_error(net::use_awaitable, ec);
    if (ec)
    {
        co_return;
    }
    co_await ws.async_accept(request, token);

    beast::flat_buffer buffer;

    for (;;)
    {
        co_await ws.async_read(buffer, token);

        if (ec == websocket::error::closed)
        {
            co_return;
        }

        if (ec)
        {
            co_return;
        }

        ws.text(ws.got_text());

        co_await ws.async_write(buffer.data(), token);

        if (ec)
        {
            std::cerr << "WebSocket write: " << ec.message() << '\n';
            co_return;
        }

        buffer.consume(buffer.size());
    }
}

net::awaitable<void> serve(tcp::socket socket)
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
    http::response<http::string_body> response;
    response.version(request.version());
    response.keep_alive(false);
    response.set(http::field::content_type, "application/json");
    if (request.target() == "/ws" && websocket::is_upgrade(request))
    {
        if (buffer.size() != 0)
        {
            co_return;
        }

        co_await webSocketServe(std::move(stream), parser.release());

        co_return;
    }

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
        std::cerr << "RoomService: shutdown: " << ec.message()
                  << '\n';
    }
}

net::awaitable<void> listen(tcp::acceptor& acceptor)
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
            serve(std::move(socket)),
            net::detached
        );
    }
}

int main()
{
    try
    {
        net::io_context io;
        tcp::acceptor acceptor(
            io,
            {net::ip::address_v4::loopback(), 8080}
        );
        std::cout << "Listening on http://127.0.0.1:8080/health"
                  << std::endl;
        net::co_spawn(
            io,
            listen(acceptor),
            [](std::exception_ptr error)
            {
                if (error)
                {
                    std::rethrow_exception(error);
                }
            }
        );
        io.run();
    }
    catch (const std::exception& error)
    {
        std::cerr << "RoomService: " << error.what() << '\n';
        return 1;
    }
}
