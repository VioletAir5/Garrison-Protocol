#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>

namespace session
{
// Only the result of the operation survives a retry. No request ID,
// connection, credentials or state snapshots belong in a receipt.
struct Receipt
{
    std::string code;
    std::string message;
    std::string roomId;
    std::string reason;
};

class CommandReceipts
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds Lifetime{120};
    static constexpr std::size_t Capacity = 1024;

    // The owner executes commands synchronously on the IO thread.
    [[nodiscard]] Receipt
    run(const std::string& id,
        const std::string& intent,
        Clock::time_point now,
        const std::function<Receipt()>& execute);

private:
    struct Entry
    {
        std::string intent;
        Clock::time_point expires;
        Receipt receipt;
    };
    std::unordered_map<std::string, Entry> m_entries;
};
} // namespace session
