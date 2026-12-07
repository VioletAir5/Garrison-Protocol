#include "Session.hpp"
#include "Outbox.hpp"
#include <optional>
#include <vector>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/error.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/websocket/stream.hpp>
#include <boost/beast/websocket/stream_base.hpp>
#include <iostream>

namespace gp
{
namespace beast = boost::beast;
namespace ws = beast::websocket;
using namespace std::chrono_literals;

class Session : public std::enable_shared_from_this<Session>
{
    ws::stream<net::ip::tcp::socket> socket_;
    const net::any_io_executor executor_;
    net::steady_timer auth_timer_, write_timer_;
    beast::flat_buffer input_;
    Outbox outbox_;
    Directory& directory_;
    std::shared_ptr<void> connection_;
    std::string actor_;
    std::shared_ptr<Slot> slot_;
    Room::Epoch epoch_{};
    std::uint64_t sequence_{};
    bool stopped_{};

    void detach()
    {
        if (!epoch_)
            return;
        auto slot = slot_;
        net::post(
            slot->strand,
            [slot, actor = actor_, epoch = epoch_]
            { slot->room.detach(actor, epoch); }
        );
        epoch_ = 0;
        slot_.reset();
    }
    void stop()
    {
        if (stopped_)
            return;
        stopped_ = true;
        detach();
        auth_timer_.cancel();
        write_timer_.cancel();
        beast::error_code ignored;
        socket_.next_layer().close(ignored);
    }
    void timeout(net::steady_timer& timer)
    {
        timer.expires_after(5s);
        timer.async_wait(
            [self = shared_from_this()](beast::error_code ec)
            {
                if (!ec)
                    self->stop();
            }
        );
    }
    // May run on a room strand. Admit before posting to the
    // connection.
    void send(Json message)
    {
        auto result = outbox_.offer(std::move(message));
        if (result == Outbox::wake)
            net::post(
                executor_,
                [self = shared_from_this()] { self->write(); }
            );
        if (result == Outbox::overflow)
            net::post(
                executor_,
                [self = shared_from_this()]
                {
                    std::cerr << "slow_consumer\n";
                    self->stop();
                }
            );
    }
    void write()
    {
        if (stopped_)
            return;
        auto item = outbox_.next();
        if (!item)
            return;
        auto& frame = *item;
        if (frame.contains("stream"))
        {
            if (frame["op"] == "snapshot")
                sequence_ = 0;
            frame["seq"] = sequence_++;
        }
        const bool terminal = frame["op"] == "replaced" ||
                              frame["op"] == "room.closed";
        auto wire = std::make_shared<std::string>(frame.dump());
        timeout(write_timer_);
        socket_.async_write(
            net::buffer(*wire),
            [self = shared_from_this(),
             wire,
             terminal](beast::error_code ec, std::size_t)
            {
                self->write_timer_.cancel();
                self->outbox_.complete();
                if (ec || terminal)
                    self->stop();
                else
                    self->write();
            }
        );
    }
    void read()
    {
        if (stopped_)
            return;
        socket_.async_read(
            input_,
            [self = shared_from_this(
             )](beast::error_code ec, std::size_t)
            {
                if (ec || !self->socket_.got_text())
                    return self->stop();
                auto raw = beast::buffers_to_string(self->input_.data(
                ));
                self->input_.consume(self->input_.size());
                auto msg = Json::parse(raw, nullptr, false);
                self->route(std::move(msg));
            }
        );
    }
    void reject(const Json& msg, const char* code)
    {
        send(failure(msg, code));
        read();
    }
    void route(Json msg)
    {
        const auto op = field(msg, "op");
        const auto rid = field(msg, "request_id");
        if (!msg.is_object() || op.empty() || rid.empty() ||
            rid.size() > 128)
            return reject(msg, "bad_message");
        for (auto it = msg.begin(); it != msg.end(); ++it)
        {
            const auto& k = it.key();
            if (k == "op" || k == "request_id")
                continue;
            if (k == "credential" && op == "auth")
                continue;
            if (k == "command_id" && op != "auth" && op != "resume")
                continue;
            if (k == "room_id" && (op == "join" || op == "watch" ||
                                   op == "resume" || op == "leave"))
                continue;
            if (k == "reservation" && op == "create")
                continue;
            if (k == "round" &&
                (op == "ready" || op == "counter.add" || op == "guard.set" ||
                 op == "defense.commit"))
                continue;
            if (k == "amount" && (op == "guard.set" || op == "defense.commit"))
                continue;
            if (k == "lane" && op == "watch.lane")
                continue;
            if (k == "text" && op == "chat")
                continue;
            return reject(msg, "bad_message");
        }
        if (actor_.empty())
        {
            if (op != "auth")
                return reject(msg, "auth_required");
            auto credential = field(msg, "credential");
            directory_.async_control(
                [self = shared_from_this(), credential = std::move(credential)]
                {
                    std::string error = "unauthorized";
                    auto actor = self->directory_.authenticate(credential, error);
                    return std::pair{std::move(actor), std::move(error)};
                },
                net::bind_executor(executor_,
                    [self = shared_from_this(), msg = std::move(msg)](auto result)
                    {
                        if (self->stopped_)
                            return;
                        auto [actor, error] = std::move(result);
                        if (actor.empty())
                        {
                            self->send(failure(msg, std::move(error)));
                            return self->read();
                        }
                        self->actor_ = std::move(actor);
                        self->auth_timer_.cancel();
                        self->send({
                            {"op", "ok"}, {"request_id", field(msg, "request_id")},
                            {"actor", self->actor_}
                        });
                        self->read();
                    }
                )
            );
            return;
        }
        if (slot_)
            return dispatch(slot_, std::move(msg));
        auto request = std::make_shared<Json>(std::move(msg));
        directory_.async_control(
            [self = shared_from_this(), actor = actor_, request]
            {
                std::string error = "room_gone";
                auto slot = self->directory_.lookup(actor, *request, error);
                return std::pair{std::move(slot), std::move(error)};
            },
            net::bind_executor(executor_,
                [self = shared_from_this(), request](auto result)
                {
                    if (self->stopped_)
                        return;
                    auto [slot, error] = std::move(result);
                    if (!slot)
                    {
                        self->send(failure(*request, std::move(error)));
                        return self->read();
                    }
                    self->dispatch(std::move(slot), std::move(*request));
                }
            )
        );
    }

    void finish(const std::shared_ptr<Slot>& slot, Room::Epoch epoch)
    {
        if (slot->room.closed())
            slot->state = Slot::retired;
        net::post(executor_,
            [self = shared_from_this(), slot, epoch]
            {
                self->slot_ = epoch ? slot : nullptr;
                self->epoch_ = epoch;
                if (self->stopped_)
                    self->detach();
                else
                    self->read();
            }
        );
    }

    void dispatch(std::shared_ptr<Slot> slot, Json msg)
    {
        // One outstanding input per socket. Only the room strand
        // touches Room.
        net::post(
            slot->strand,
            [self = shared_from_this(),
             slot,
             actor = actor_,
             epoch = epoch_,
             msg = std::move(msg)]() mutable
            {
                if (!epoch && slot->state == Slot::publishing && field(msg, "op") == "create")
                {
                    self->send(failure(msg, "not_ready"));
                    return self->finish(slot, 0);
                }
                if (epoch)
                {
                    if (!slot->room.apply(actor, epoch, msg, Clock::now(),
                        [&directory = self->directory_, &slot](const auto& tasks) {
                            return directory.submit_battles(slot, tasks);
                        }))
                        epoch = 0;
                }
                else
                {
                    const bool activating = slot->state == Slot::activating;
                    // Hold the initial receipt and snapshot until the new room
                    // can be discovered through the shared directory.
                    auto pending = std::make_shared<std::optional<std::vector<Json>>>();
                    if (activating)
                        pending->emplace();
                    auto deliver = [weak = self->weak_from_this(), pending](Json outgoing)
                    {
                        if (*pending)
                            (*pending)->push_back(std::move(outgoing));
                        else if (auto session = weak.lock())
                            session->send(std::move(outgoing));
                    };
                    epoch = slot->room.attach(actor, msg, deliver);
                    if (activating && epoch)
                    {
                        slot->state = Slot::publishing;
                        self->directory_.async_control(
                            [self, slot] { return self->directory_.publish(*slot); },
                            net::bind_executor(slot->strand,
                                [self, slot, actor, epoch, pending, deliver,
                                 msg = std::move(msg)](std::string error) mutable
                                {
                                    auto frames = std::move(pending->value());
                                    pending->reset();
                                    if (error.empty())
                                    {
                                        slot->state = Slot::live;
                                        for (auto& frame : frames)
                                            deliver(std::move(frame));
                                    }
                                    else
                                    {
                                        slot->state = Slot::activating;
                                        slot->room.detach(actor, epoch);
                                        epoch = 0;
                                        deliver(failure(msg, std::move(error)));
                                    }
                                    self->finish(slot, epoch);
                                }
                            )
                        );
                        return;
                    }
                    if (activating)
                    {
                        for (auto& frame : pending->value())
                            self->send(std::move(frame));
                        pending->reset();
                    }
                }
                self->finish(slot, epoch);
            }
        );
    }

public:
    Session(
        net::ip::tcp::socket socket,
        Directory& directory,
        std::shared_ptr<void> connection
    )
        : socket_(std::move(socket))
        , executor_(socket_.get_executor())
        , auth_timer_(executor_)
        , write_timer_(executor_)
        , directory_(directory)
        , connection_(std::move(connection))
    {
    }
    void start(Request request)
    {
        // Send small replies and subsequent events without waiting for a delayed ACK.
        beast::error_code option_error;
        socket_.next_layer().set_option(net::ip::tcp::no_delay(true), option_error);
        if (option_error)
            return stop();
        socket_.read_message_max(8192);
        socket_.set_option(ws::stream_base::timeout{5s, 45s, true});
        socket_.async_accept(
            request,
            [self = shared_from_this()](beast::error_code ec)
            {
                if (ec)
                    return self->stop();
                self->timeout(self->auth_timer_);
                self->read();
            }
        );
    }
};

void upgrade(
    net::ip::tcp::socket socket,
    Request request,
    Directory& directory,
    std::shared_ptr<void> connection
)
{
    std::make_shared<Session>(
        std::move(socket),
        directory,
        std::move(connection)
    )
        ->start(std::move(request));
}
} // namespace gp
