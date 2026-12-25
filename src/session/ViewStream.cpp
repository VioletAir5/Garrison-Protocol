#include "session/ViewStream.hpp"

#include <stdexcept>
#include <utility>

namespace session
{
ViewStream::ViewStream(
    std::string roomId, std::string id, Number epoch
)
    : m_roomId(std::move(roomId))
    , m_id(std::move(id))
    , m_epoch(epoch)
{
    if (m_roomId.empty() || m_id.empty() || !epoch)
        throw std::invalid_argument("invalid view binding");
}

bool ViewStream::matches(const std::string& roomId, Number epoch)
    const
{
    return m_roomId == roomId && m_epoch == epoch;
}

void ViewStream::commit(Number seq)
{
    if (seq != m_nextSeq || seq > MaxSeq)
        throw std::logic_error("invalid view sequence");
    ++m_nextSeq;
}
} // namespace session
