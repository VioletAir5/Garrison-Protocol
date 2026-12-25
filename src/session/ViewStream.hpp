#pragma once

#include <cstdint>
#include <string>

namespace session
{
// Negotiated for a single binding. Keep the session layer free of
// JSON and protocol parser dependencies.
struct Capabilities
{
    bool commands = false;
    bool view = false;
    bool counter = false;
    bool chat = false;
    bool garrison = false;
};

class ViewStream
{
public:
    using Number = std::uint64_t;
    static constexpr Number MaxSeq = 9007199254740991ULL;

    ViewStream(std::string roomId, std::string id, Number epoch);

    [[nodiscard]] const std::string& id() const
    {
        return m_id;
    }
    [[nodiscard]] const std::string& roomId() const
    {
        return m_roomId;
    }
    [[nodiscard]] Number nextSeq() const
    {
        return m_nextSeq;
    }
    [[nodiscard]] bool
    matches(const std::string& roomId, Number epoch) const;

    // A prepared frame does not advance the cursor. Commit only
    // frames accepted into this recipient's ordered output.
    void commit(Number seq);

private:
    std::string m_roomId;
    std::string m_id;
    Number m_epoch;
    Number m_nextSeq = 1;
};
} // namespace session
