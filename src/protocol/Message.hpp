#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace protocol
{
using RequestId = std::optional<std::uint32_t>;

struct Message
{
    std::string type;
    RequestId requestId;
    // Own only validated fields. Never retain a view into Beast's
    // read buffer.
    nlohmann::json fields = nlohmann::json::object();
};
} // namespace protocol
