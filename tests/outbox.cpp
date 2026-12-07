#include "Outbox.hpp"
#include <stdexcept>
using gp::Outbox;
using Json = Outbox::Json;
void check(bool b)
{
    if (!b)
        throw std::runtime_error("outbox invariant failed");
}
int main()
{
    Outbox queue;
    auto frame = [](int n) {
        return Json{{"op", "update"}, {"stream", "a"}, {"value", n}};
    };
    check(queue.offer(frame(1)) == Outbox::wake);
    check(queue.next()->at("value") == 1);
    check(queue.offer(frame(2)) == Outbox::queued);
    queue.offer(frame(3));
    queue.offer({{"op", "ok"}});
    queue.offer(frame(4));
    queue.complete();
    check(queue.next()->at("value") == 3);
    queue.complete();
    check(queue.next()->at("op") == "ok");
    queue.complete();
    check(queue.next()->at("value") == 4);
    queue.complete();
    check(!queue.next());

    Json chat = {{"op", "chat.event"}};
    check(queue.offer(chat) == Outbox::wake);
    check(queue.next().has_value());
    for (std::size_t i = 1; i < Outbox::max_frames; ++i)
        check(queue.offer(chat) == Outbox::queued);
    check(queue.offer(chat) == Outbox::overflow);
    check(queue.offer(chat) == Outbox::sealed);

    Outbox bytes;
    chat["text"] = std::string(70000, 'x');
    check(bytes.offer(chat) == Outbox::wake);
    check(bytes.next().has_value());
    check(bytes.offer(chat) == Outbox::overflow);
}
