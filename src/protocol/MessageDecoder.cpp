#include "protocol/MessageDecoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace protocol
{
namespace
{
using Json = nlohmann::json;

// Required fields fail the same type checks when absent or null.
const Json& field(const Json& object, const char* key)
{
    static const Json missing;
    const auto it = object.find(key);
    return it == object.end() ? missing : *it;
}

// Only inspect strings after the JSON parser has validated their
// UTF-8.
bool validText(const Json& value, std::size_t maxUnits)
{
    if (!value.is_string())
        return false;
    const auto& text = value.get_ref<const std::string&>();
    std::size_t units = 0;
    bool visible = false;
    // ECMAScript trim whitespace (including the ideographic space and
    // BOM).
    constexpr std::string_view spaces =
        " \t\n\r\f\v\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005"
        "\u2006\u2007\u2008\u2009\u200a\u2028\u2029\u202f\u205f\u3000"
        "\ufeff";
    for (std::size_t i = 0; i < text.size();)
    {
        auto c = static_cast<unsigned char>(text[i]);
        std::size_t width = c < 0x80   ? 1
                            : c < 0xe0 ? 2
                            : c < 0xf0 ? 3
                                       : 4;
        units += width == 4 ? 2 : 1;
        if (units > maxUnits)
            return false;
        if (spaces.find(std::string_view(text).substr(i, width)) ==
            std::string_view::npos)
            visible = true;
        i += width;
    }
    return visible;
}

bool validCommandId(const Json& value)
{
    if (!value.is_string())
        return false;
    const auto& id = value.get_ref<const std::string&>();
    return !id.empty() && id.size() <= 64 &&
           id.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz"
                                "ABCDEFGHIJKLMNOPQRSTUVWXYZ_-"
           ) == std::string::npos;
}

bool validNumber(const Json& value, std::uint64_t max)
{
    // JSON.parse considers 1.0 and 1e0 integers too.
    if (!value.is_number())
        return false;
    const double v = value.get<double>();
    return v >= 0 && v <= static_cast<double>(max) &&
           std::trunc(v) == v;
}

bool decodeHello(const Json& input, const Json& gp, Json& fields)
{
    if (!validText(field(input, "name"), 12))
        return false;
    if (input.contains("version") && input.at("version") != 1)
        return false;
    fields["name"] = input.at("name");
    fields["version"] = 1;
    if (input.contains("token"))
    {
        if (!validText(input.at("token"), 64))
            return false;
        fields["token"] = input.at("token");
    }
    if (input.contains("noReplace"))
    {
        if (!input.at("noReplace").is_boolean())
            return false;
        fields["noReplace"] = input.at("noReplace");
    }
    if (input.contains("claimAt"))
    {
        const auto& claim = input.at("claimAt");
        if (!claim.is_number() || claim < 0 ||
            claim > 9007199254740991ULL)
            return false;
        fields["claimAt"] = claim;
    }
    if (gp.contains("roomId"))
    {
        if (!validText(gp.at("roomId"), 64) ||
            !input.contains("token"))
            return false;
        fields["gp"]["roomId"] = gp.at("roomId");
    }
    if (gp.contains("caps"))
    {
        const auto& caps = gp.at("caps");
        if (!caps.is_array())
            return false;
        Json known = Json::array();
        for (const auto& cap : caps)
        {
            if (!cap.is_string())
                return false;
            if (cap != "cmd.v1" && cap != "view.v1" &&
                cap != "counter.v1" && cap != "chat.v1" &&
                cap != "garrison.v1")
                continue;
            if (std::find(known.begin(), known.end(), cap) ==
                known.end())
                known.push_back(cap);
        }
        fields["gp"]["caps"] = std::move(known);
    }
    return true;
}

bool decodeCommand(
    const Json& input,
    const Json& gp,
    Message& msg,
    CommandPolicy policy
)
{
    const auto& type = msg.type;
    auto& fields = msg.fields;
    const bool gameplay = type == "g.ready" ||
                          type == "gp.counter.inc" ||
                          type == "g.order";
    const bool chat = type == "gp.chat.send";
    const bool inRoom = gameplay || chat || type == "room.leave";

    if (type == "room.create")
    {
        const auto& mode = field(input, "mode");
        if (mode == "garrison")
        {
            const auto& size = field(input, "players");
            if (!size.is_number_unsigned() || size.get<std::uint64_t>() < 1 ||
                size.get<std::uint64_t>() > 4)
                return false;
            fields["players"] = size;
        }
        else if (mode != "coop")
            return false;
        for (auto key :
             {"difficulty",
              "version",
              "plugins",
              "test",
              "modeId",
              "soloUnlimited"})
            if (input.contains(key))
                return false;
        fields["mode"] = mode;
    }
    else if (type == "room.join" || type == "room.spectate")
    {
        const auto& code = field(input, "code");
        if (!code.is_string())
            return false;
        auto normalized = code.get<std::string>();
        if (normalized.size() != 4)
            return false;
        for (char& c : normalized)
        {
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
            if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z'))
                return false;
        }
        fields["code"] = std::move(normalized);
    }
    else if (type == "g.order")
    {
        const auto& op = field(input, "op");
        auto index = [&](const char* key, std::uint64_t limit)
        {
            const auto& value = field(input, key);
            if (!value.is_number_unsigned() || value.get<std::uint64_t>() >= limit)
                return false;
            fields[key] = value;
            return true;
        };
        if (op == "buy" || op == "sell" || op == "move")
        {
            if (!index("from", op == "buy" ? 3 : 9) ||
                (op == "move" && !index("to", 9)))
                return false;
        }
        else if (op == "freeze")
        {
            if (!field(input, "value").is_boolean())
                return false;
            fields["value"] = input.at("value");
        }
        else if (op != "reroll")
            return false;
        fields["op"] = op;
    }
    else if (type == "g.ready")
    {
        if (!field(input, "ready").is_boolean())
            return false;
        fields["ready"] = input.at("ready");
    }
    else if (chat)
    {
        const auto& text = field(input, "text");
        if (!validText(text, 512) ||
            text.get_ref<const std::string&>().size() > 512)
            return false;
        fields["text"] = text;
    }
    else if (!inRoom)
        return false;

    // An incomplete extension must never turn into an unprotected
    // legacy write.
    if (policy == CommandPolicy::Required || gameplay || chat ||
        gp.contains("commandId") || gp.contains("roomId") ||
        gp.contains("round"))
    {
        if (!msg.requestId || !validCommandId(field(gp, "commandId")))
            return false;
        auto& ext = fields["gp"];
        ext["commandId"] = gp.at("commandId");
        if (inRoom)
        {
            if (!validText(field(gp, "roomId"), 64))
                return false;
            ext["roomId"] = gp.at("roomId");
        }
        if (gameplay)
        {
            const auto& round = field(gp, "round");
            if (!validNumber(round, 9007199254740991ULL) ||
                round == 0)
                return false;
            ext["round"] = round.get<std::uint64_t>();
        }
    }
    return true;
}

struct InvalidStructure
{
};

Json parseFrame(std::string_view text)
{
    // nlohmann normally keeps the last duplicate. Check decoded keys
    // before insertion.
    std::vector<std::set<std::string>> objects;
    using Event = Json::parse_event_t;
    auto check = [&](int depth, Event event, Json& value)
    {
        if (depth > 32)
            throw InvalidStructure{};
        if (event == Event::object_start)
            objects.emplace_back();
        if (event == Event::object_end)
            objects.pop_back();
        if (event == Event::key &&
            !objects.back().insert(value.get<std::string>()).second)
            throw InvalidStructure{};
        return true;
    };
    return Json::parse(text.begin(), text.end(), check, false);
}
} // namespace

DecodeResult
MessageDecoder::decode(std::string_view text, CommandPolicy policy)
{
    if (text.empty() || text.size() > 16 * 1024 ||
        text.find('\0') != std::string_view::npos)
        return DecodeError{};

    Json input;
    try
    {
        input = parseFrame(text);
    }
    catch (const InvalidStructure&)
    {
        return DecodeError{};
    }
    if (!input.is_object())
        return DecodeError{};

    Message msg;
    if (input.contains("rid"))
    {
        const auto& rid = input.at("rid");
        if (!validNumber(rid, 2147483648ULL))
            return DecodeError{};
        msg.requestId = rid.get<std::uint32_t>();
    }
    const DecodeError bad{msg.requestId};
    const auto& type = field(input, "t");
    if (!type.is_string())
        return bad;
    msg.type = type.get<std::string>();

    const auto& gp = field(input, "gp");
    if (input.contains("gp") && !gp.is_object())
        return bad;

    if (msg.type == "ping")
    {
        const auto& c = field(input, "c");
        if (!c.is_number() || !std::isfinite(c.get<double>()))
            return bad;
        msg.fields["c"] = c;
    }
    else if (msg.type == "hello")
    {
        if (!decodeHello(input, gp, msg.fields))
            return bad;
    }
    else if (msg.type != "state.resync" &&
             !decodeCommand(input, gp, msg, policy))
        return bad;
    return msg;
}
} // namespace protocol
