#include "session/CommandReceipts.hpp"

namespace session
{
Receipt CommandReceipts::run(
    const std::string& id,
    const std::string& intent,
    Clock::time_point now,
    const std::function<Receipt()>& execute
)
{
    auto found = m_entries.find(id);
    if (found != m_entries.end() && now < found->second.expires)
    {
        if (found->second.intent != intent)
            return {
                .code = "BAD_MSG",
                .message = "command ID already used",
                .reason = "COMMAND_CONFLICT"};
        return found->second.receipt;
    }

    if (found != m_entries.end())
        m_entries.erase(found);
    if (m_entries.size() >= Capacity)
    {
        std::erase_if(
            m_entries,
            [now](const auto& item)
            { return item.second.expires <= now; }
        );
        if (m_entries.size() >= Capacity)
            return {.code = "RATE", .message = "receipt limit"};
    }

    // Reserve before mutating the room. A retry must never rerun a
    // partially completed command if an unexpected exception escapes.
    auto [it, inserted] = m_entries.emplace(
        id,
        Entry{
            intent,
            now + Lifetime,
            {.code = "INTERNAL", .message = "request failed"}}
    );
    it->second.receipt = execute();
    return it->second.receipt;
}
} // namespace session
