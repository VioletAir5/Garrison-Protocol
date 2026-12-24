#include "net/WebSocketSession.hpp"

#include <atomic>
#include <mutex>
#include <stdexcept>
#include <utility>

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/error.hpp>
#include <boost/beast/core/role.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/websocket/stream_base.hpp>

WebSocketSession::WebSocketSession(beast::tcp_stream stream)
    : m_ws(std::move(stream))
{
    m_ws.next_layer().expires_never();

    m_ws.set_option(websocket::stream_base::timeout::suggested(
        beast::role_type::server
    ));

    m_ws.read_message_max(MAX_MESSAGE_BYTES);
}

net::awaitable<void>
WebSocketSession::run(Request request, MessageHandler handler)
{
    beast::error_code ec;
    auto token = net::redirect_error(net::use_awaitable, ec);

    co_await m_ws.async_accept(request, token);
    if (ec)
    {
        throw std::runtime_error("websocket handshake failed");
    }

    try
    {
        co_await readLoop(handler);
    }
    catch (...)
    {
        stop();
        throw;
    }
    stop();
}

bool WebSocketSession::tryEnqueue(const std::string& frame) noexcept
{
    try
    {
        send(std::string(frame));
        return true;
    }
    catch (...)
    {
        stop();
        return false;
    }
}

void WebSocketSession::send(std::string&& message)
{
    const auto bytes = message.size();

    if (bytes > MAX_MESSAGE_BYTES)
    {
        throw std::runtime_error(
            "[WebSocketSession] message too large"
        );
    }

    {
        std::lock_guard<std::mutex> lock(m_writeLock);

        if (m_close.load(std::memory_order_acquire))
        {
            throw std::runtime_error(
                "[WebSocketSession] send after close"
            );
        }

        if (m_pendingCount >= MAX_QUEUE_SIZE)
        {
            throw std::runtime_error(
                "[WebSocketSession] queue size limit"
            );
        }

        if (bytes > MAX_QUEUE_BYTES - m_pendingBytes)
        {
            throw std::runtime_error("pending bytes limit");
        }

        m_sendQueue.push_back(std::move(message));
        m_pendingBytes += bytes;
        ++m_pendingCount;

        if (m_writing)
        {
            return;
        }

        m_writing = true;
    }

    auto self = shared_from_this();

    net::co_spawn(
        m_ws.get_executor(),
        self->writeLoop(),
        [self](std::exception_ptr ep)
        {
            if (ep)
            {
                self->stop();
            }
        }
    );
}

net::awaitable<void>
WebSocketSession::readLoop(const MessageHandler& handler)
{
    beast::error_code ec;
    auto token = net::redirect_error(net::use_awaitable, ec);
    for (;;)
    {
        if (m_close.load(std::memory_order_acquire))
        {
            co_return;
        }

        co_await m_ws.async_read(m_readBuffer, token);

        if (ec || m_close.load(std::memory_order_acquire))
        {
            co_return;
        }

        if (!m_ws.got_text())
        {
            co_await m_ws.async_close(
                websocket::close_code::unknown_data,
                token
            );
            co_return;
        }

        std::string message = beast::buffers_to_string(
            m_readBuffer.data()
        );

        m_readBuffer.consume(m_readBuffer.size());

        for (auto& frame : handler(message))
            send(std::move(frame));
    }
}

net::awaitable<void> WebSocketSession::writeLoop()
{
    beast::error_code ec;
    auto token = net::redirect_error(net::use_awaitable, ec);

    std::vector<std::string> sendQueue;

    while (!m_close.load(std::memory_order_acquire))
    {
        {
            std::lock_guard<std::mutex> lock(m_writeLock);

            if (m_sendQueue.empty())
            {
                m_writing = false;
                co_return;
            }

            sendQueue.swap(m_sendQueue);
        }

        for (auto& sendString : sendQueue)
        {
            if (m_close.load(std::memory_order_acquire))
            {
                co_return;
            }
            co_await m_ws.async_write(net::buffer(sendString), token);

            if (ec)
            {
                throw std::runtime_error(
                    "[WebSocketSession] fail to send message"
                );
            }

            // A message counts against the limit until its write
            // completes.
            std::lock_guard<std::mutex> lock(m_writeLock);
            m_pendingBytes -= sendString.size();
            --m_pendingCount;
        }

        sendQueue.clear();
    }
}

void WebSocketSession::stop() noexcept
{
    if (m_close.exchange(true))
    {
        return;
    }

    // Unblock the other coroutine if a read or write failed.
    beast::error_code ec;
    auto _ = beast::get_lowest_layer(m_ws).socket().close(ec);
}
