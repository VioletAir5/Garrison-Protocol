#include <bits/chrono.h>

#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility> // std::exchange is used by Boost.Asio 1.74.
#include <vector>

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>

namespace net = boost::asio;
using namespace std::chrono_literals;

namespace
{
thread_local unsigned worker_id = 0;

class Trace
{
public:
    void
    log(std::string_view subject,
        std::string_view event,
        std::string_view detail = {})
    {
        std::lock_guard lock(mutex_);
        const auto elapsed = std::chrono::duration_cast<
            std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start_
        );
        const auto thread = worker_id == 0
                                ? std::string("driver")
                                : "io-" + std::to_string(worker_id);
        std::cout << std::right << std::setw(2) << ++sequence_ << "  "
                  << std::setw(4) << elapsed.count() << " ms  "
                  << std::left << std::setw(6) << thread << "  "
                  << std::setw(7) << subject << "  " << event;
        if (!detail.empty())
            std::cout << "  " << detail;
        std::cout << '\n';
    }

private:
    std::mutex mutex_;
    const std::chrono::steady_clock::time_point
        start_ = std::chrono::steady_clock::now();
    unsigned sequence_ = 0;
};

net::awaitable<void>
task(Trace& trace, unsigned id, std::chrono::milliseconds delay)
{
    const auto name = "task-" + std::to_string(id);
    const auto before_timer = worker_id;
    trace.log(name, "START");

    const auto executor = co_await net::this_coro::executor;
    net::steady_timer timer(executor, delay);
    trace.log(
        name,
        "AWAIT timer",
        std::to_string(delay.count()) + " ms"
    );
    co_await timer.async_wait(net::use_awaitable);
    trace.log(
        name,
        "RESUME timer",
        before_timer == worker_id ? "same worker" : "different worker"
    );

    trace.log(name, "AWAIT post", "schedule continuation");
    co_await net::post(executor, net::use_awaitable);
    trace.log(name, "RESUME post");
    trace.log(name, "END");
}

void run_context(net::io_context& io, Trace& trace, unsigned id)
{
    worker_id = id;
    trace.log("loop", "ENTER");
    io.run();
    trace.log("loop", "EXIT");
    worker_id = 0;
}
} // namespace

int main(int argc, char* argv[])
{
    unsigned workers = 1;
    if (argc == 2)
    {
        const std::string_view input(argv[1]);
        const auto end = input.data() + input.size();
        const auto parsed = std::from_chars(
            input.data(),
            end,
            workers
        );
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            workers = 0;
    }
    if (argc > 2 || workers < 1 || workers > 3)
    {
        std::cerr << "Usage: demo [workers: 1..3]\n";
        return 1;
    }

    Trace trace;
    net::io_context io;
    trace.log(
        "driver",
        "SPAWN",
        "task-1=600 ms, task-2=200 ms, task-3=400 ms"
    );
    net::co_spawn(io, task(trace, 1, 600ms), net::detached);
    net::co_spawn(io, task(trace, 2, 200ms), net::detached);
    net::co_spawn(io, task(trace, 3, 400ms), net::detached);
    net::post(
        io,
        [&trace]
        { trace.log("loop", "CALLBACK", "ordinary posted handler"); }
    );

    std::vector<std::jthread> extra_workers;
    for (unsigned id = 2; id <= workers; ++id)
        extra_workers.emplace_back([&io, &trace, id]
                                   { run_context(io, trace, id); });
    run_context(io, trace, 1);
    for (auto& worker : extra_workers)
        worker.join();
    trace.log("driver", "DONE");
}
