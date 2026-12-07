#pragma once

#include "room/Room.hpp"
#include <string_view>

namespace gp
{
class RedisDirectory
{
public:
    using Json = Room::Json;

    RedisDirectory(unsigned short port, std::string node, std::string boot);

    Json call(std::string_view operation, const Json& input = Json::object()) const;

private:
    unsigned short port_;
    std::string node_, boot_;
};
} // namespace gp
