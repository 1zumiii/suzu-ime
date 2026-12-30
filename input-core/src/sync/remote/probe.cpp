#include "sync/remote/probe.h"

#include <utility>

#include "sync/remote/transfer.h"

namespace suzu::input::sync::remote {

Probe probe(Store & store, const std::string & name, const std::function<bool()> & cancelled) {
    Probe p;
    const auto stop = [&](Probe::Step step, Result r) {
        if (cancelled && cancelled()) r = {Error::Cancelled, "cancelled", 0};
        p.step = step;
        p.failure = std::move(r);
        return !p.ok();
    };
    std::vector<Entry> entries;
    if (stop(Probe::Step::List, store.list(&entries))) return p;
    p.spaces = spaces_in(entries);

    const std::string data = "Suzu " + name + std::string("\r\n\0\xff", 4);
    std::string back;
    if (!stop(Probe::Step::Write, store.put(name, data)) && !stop(Probe::Step::Read, store.get(name, &back))) {
        if (back != data) p.failure = {Error::Other, "mismatch", 0};
        else stop(Probe::Step::List, store.list(&entries));   // 有的服务要过一会儿才列得出来，没列出不算失败
    }
    // 报错时也可能已经写进去了，都试着删一次
    p.left_over = store.remove(name).error != Error::None;
    return p;
}

}  // namespace suzu::input::sync::remote
