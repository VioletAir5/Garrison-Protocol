#include "protocol/MessageDecoder.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <variant>

using namespace protocol;

namespace
{
void require(bool ok, const std::string& reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

Message accept(
    std::string_view input,
    CommandPolicy policy = CommandPolicy::Legacy
)
{
    auto result = MessageDecoder::decode(input, policy);
    require(
        std::holds_alternative<Message>(result),
        "unexpected rejection: " + std::string(input)
    );
    return std::get<Message>(std::move(result));
}

void reject(
    std::string_view input,
    RequestId rid = {},
    CommandPolicy policy = CommandPolicy::Legacy
)
{
    auto result = MessageDecoder::decode(input, policy);
    auto error = std::get_if<DecodeError>(&result);
    require(
        error && error->requestId == rid,
        "expected BAD_MSG with matching rid: " + std::string(input)
    );
}

void envelope()
{
    auto ping = accept(
        R"({"t":"ping","c":42.5,"rid":0,"playerId":"fake","extra":[1]})"
    );
    require(
        ping.type == "ping" && ping.requestId == 0 &&
            ping.fields == nlohmann::json{{"c", 42.5}},
        "ping fields"
    );
    require(
        !accept(R"({"t":"ping","c":0})").requestId,
        "missing rid"
    );
    require(
        accept(R"({"t":"ping","c":0,"rid":2147483648})").requestId ==
            2147483648U,
        "max rid"
    );
    for (const auto* rid :
         {"-1", "1.25", "2147483649", "true", "null", R"("1")"})
        reject(
            std::string(R"({"t":"ping","c":1,"rid":)") + rid + "}"
        );
    for (const auto* bad :
         {"",
          "[]",
          "null",
          "true",
          "{}",
          "{",
          R"({"t":"ping","c":1}x)",
          R"({"t":"ping","c":1,"c":2})",
          R"({"t":"ping","c":1,"extra":{"a":0,"\u0061":1}})",
          R"({"t":"ping","c":1e400})",
          R"({"t":"ping","c":1,"gp":[]})"})
        reject(bad);
    reject(R"({"rid":0,"t":"ping","c":false})", 0);
    reject(R"({"rid":9,"t":"pong"})", 9);
    reject(R"({"rid":3,"t":"unknown"})", 3);
    reject(R"({"rid":4,"t":42})", 4);
    std::string frame = R"({"t":"ping","c":0})";
    reject(frame + '\0' + "x");
    reject(frame + std::string(1, '\xff'));
    reject(
        R"({"t":"ping","c":0,"extra":)" + std::string(100, '[') +
        "0" + std::string(100, ']') + "}"
    );
    frame.resize(16384, ' ');
    accept(frame);
    reject(frame + " ");
}

void handshake()
{
    auto hello = accept(
        R"({"t":"hello","name":"甲","gp":{"caps":["cmd.v1","cmd.v1","unknown"]}})"
    );
    require(
        hello.fields.at("version") == 1 &&
            hello.fields.at("gp").at("caps") ==
                nlohmann::json::array({"cmd.v1"}),
        "hello defaults"
    );
    accept(R"({"t":"hello","name":"😀😀😀😀😀😀"})");
    reject(R"({"t":"hello","name":"😀😀😀😀😀😀a"})");
    reject(R"({"t":"hello","name":"　 "})");
    reject(R"({"t":"hello","name":"甲","version":2,"rid":2})", 2);
    reject(R"({"t":"hello","name":"甲","gp":{"caps":[false]}})");
    reject(R"({"t":"hello","name":"甲","token":42})");
    accept(
        R"({"t":"hello","name":"甲","token":"test","noReplace":true,"gp":{"roomId":"r7"}})"
    );
}

void commands()
{
    auto join = accept(
        R"({"t":"room.join","code":"a7k2","role":"host"})"
    );
    require(
        join.fields == nlohmann::json{{"code", "A7K2"}},
        "normalized code"
    );
    accept(R"({"t":"room.spectate","code":"A123"})");
    accept(R"({"t":"room.create","mode":"coop"})");
    accept(R"({"t":"room.leave"})");
    accept(R"({"t":"state.resync"})", CommandPolicy::Required);
    accept(
        R"({"t":"room.join","code":"A123","rid":7,"gp":{"commandId":"join-1"}})",
        CommandPolicy::Required
    );
    reject(
        R"({"t":"room.join","code":"A123","rid":7})",
        7,
        CommandPolicy::Required
    );
    reject(
        R"({"t":"room.leave","rid":7,"gp":{"commandId":"leave"}})",
        7
    );
    reject(R"({"t":"room.create","mode":"coop","version":"x"})");
    reject(R"({"t":"room.create","mode":"solo"})");
    reject(R"({"t":"room.join","code":"A!23"})");
    reject(R"({"t":"room.ready","ready":true})");
    reject(R"({"t":"g.ready","ready":true,"rid":1})", 1);
    auto ready = accept(
        R"({"t":"g.ready","rid":0,"ready":false,"gp":{"commandId":"x","roomId":"r","round":1,"extra":0}})"
    );
    require(
        ready.fields.at("ready") == false &&
            !ready.fields.at("gp").contains("extra"),
        "ready fields"
    );
    auto cmd = nlohmann::json::parse(
        R"({"t":"gp.counter.inc","rid":1,"gp":{"commandId":"a_1","roomId":"r","round":1}})"
    );
    accept(cmd.dump());
    cmd["gp"]["round"] = 0;
    reject(cmd.dump(), 1);
    cmd["gp"]["round"] = 9007199254740992ULL;
    reject(cmd.dump(), 1);
    cmd["gp"]["round"] = 1;
    cmd["gp"]["commandId"] = "bad/id";
    reject(cmd.dump(), 1);
    cmd["gp"] = {{"roomId", "r"}, {"commandId", "chat-1"}};
    cmd["t"] = "gp.chat.send";
    cmd["text"] = std::string(509, 'x') + "甲";
    accept(cmd.dump());
    cmd["text"] = std::string(510, 'x') + "甲";
    reject(cmd.dump(), 1);
    cmd["text"] = "  \n";
    reject(cmd.dump(), 1);
}
} // namespace

int main()
{
    try
    {
        envelope();
        handshake();
        commands();
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
