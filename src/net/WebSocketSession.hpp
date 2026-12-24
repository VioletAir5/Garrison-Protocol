#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
// Boost.Asio 1.74 uses std::exchange in awaitable.hpp.
#include <utility> // IWYU pragma: keep

#include <boost/asio/awaitable.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/websocket/stream.hpp>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = net::ip::tcp;

class WebSocketSession
    : public std::enable_shared_from_this<WebSocketSession>
{
public:
    using MessageHandler = std::function<
        std::vector<std::string>(std::string_view)>;
    using Request = http::request<http::string_body>;

    static constexpr std::size_t MAX_QUEUE_SIZE = 128;
    static constexpr std::size_t MAX_QUEUE_BYTES = 256 * 1024;
    static constexpr std::size_t MAX_MESSAGE_BYTES = 16 * 1024;

    explicit WebSocketSession(beast::tcp_stream stream);

    net::awaitable<void> run(Request request, MessageHandler handler);

    void send(std::string&& message);

    // On the connection's IO thread. Rejection closes only this
    // connection so it can resume with a fresh snapshot.
    [[nodiscard]] bool tryEnqueue(const std::string& frame) noexcept;

private:
    net::awaitable<void> readLoop(const MessageHandler& handler);

    net::awaitable<void> writeLoop();

    void stop() noexcept;

private:
    websocket::stream<beast::tcp_stream> m_ws;

    beast::flat_buffer m_readBuffer;

    std::vector<std::string> m_sendQueue;
    std::size_t m_pendingBytes{0};
    std::size_t m_pendingCount{0};

    std::mutex m_writeLock;

    bool m_writing{false};
    std::atomic<bool> m_close{false};
};
