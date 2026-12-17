#pragma once

#include <string_view>
#include <variant>

#include "protocol/Message.hpp"

namespace protocol
{
struct DecodeError
{
    RequestId requestId;
    static constexpr auto code = "BAD_MSG";
};

using DecodeResult = std::variant<Message, DecodeError>;

// Select Required after negotiating cmd.v1 on this connection.
enum class CommandPolicy
{
    Legacy,
    Required
};

class MessageDecoder
{
public:
    [[nodiscard]] static DecodeResult decode(
        std::string_view text,
        CommandPolicy policy = CommandPolicy::Legacy
    );
};
} // namespace protocol
