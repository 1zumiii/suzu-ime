#include "sync/remote/transfer.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <utility>

#include "sync/folder_files.h"

namespace suzu::input::sync::remote {

namespace fs = std::filesystem;

namespace {

constexpr int kMaxRounds = 16;

// 换服务器、改设置或等一会儿才可能好，接着请求别的文件没有意义
bool hopeless(Error e) {
    return e != Error::None && e != Error::NotFound && e != Error::Network && e != Error::Other;
}

class Runner {
public:
    Runner(Store & store, CorePort & core, const Task & task, const std::function<bool()> & cancelled)
        : store_(store), core_(core), task_(task), cancelled_(cancelled) {}

    Outcome run(const std::string & server) {
        if (!core_.begin(task_, &plan_)) {
            out_.busy = true;
            return out_;
        }
        dir_ = fs::u8path(plan_.dir);
        load_versions(server);
        if (fetch_all()) rounds();
        save_versions();
        out_.ok = !out_.moved && !out_.busy && out_.error.empty() && out_.failure.error == Error::None && out_.blocked.empty();
        if (out_.failure.error != Error::None) core_.end(plan_.run, name_of(out_.failure.error));
        return out_;
    }

private:
    fs::path in(const std::string & name) const { return dir_ / "in" / fs::u8path(name); }

    bool fail(Result r) {
        out_.failure = std::move(r);
        return false;
    }

    template <class F> Result call(F && f) {
        if (cancelled_ && cancelled_()) return {Error::Cancelled, "cancelled", 0};
        return f();
    }

    // 读一个文件放进镜像。changed：与原来的镜像不同
    Result fetch(const std::string & name, bool * changed = nullptr) {
        std::string data, old;
        const Result r = call([&] { return store_.get(name, &data); });
        const bool had = folder::read_file(in(name), &old);
        if (r.error == Error::NotFound) {
            std::error_code ec;
            fs::remove(in(name), ec);
            versions_.erase(name);
            if (changed) *changed = had;
            return r;
        }
        if (r.error != Error::None) return r;
        if (changed) *changed = !had || old != data;
        if (had && old == data) return r;
        versions_.erase(name);
        return folder::write_file(in(name), data) ? r : Result{Error::Other, "local_write", 0};
    }

    // 换码标记、目录列表、有变化的包。没法接着做时返回 false
    bool fetch_all() {
        if (const Result r = fetch(plan_.moved); r.error != Error::None && r.error != Error::NotFound) return fail(r);
        std::vector<Entry> entries;
        if (const Result r = call([&] { return store_.list(&entries); }); r.error != Error::None) return fail(r);
        // 列表只用来发现文件：见过的包和本机的包不在列表里时，按文件名直接读
        std::map<std::string, std::string> names;
        names[plan_.own];
        for (const auto & n : plan_.known) names[n];
        for (const auto & e : entries) {
            std::string space;
            if (parse_bundle_name(e.name, &space, nullptr) &&
                std::find(plan_.spaces.begin(), plan_.spaces.end(), space) != plan_.spaces.end()) names[e.name] = e.version;
        }
        for (const auto & [name, version] : names) {
            std::error_code ec;
            const auto seen = versions_.find(name);
            if (!version.empty() && seen != versions_.end() && seen->second == version && fs::exists(in(name), ec)) continue;
            if (offline_) {
                report_.unread.push_back(name);
                continue;
            }
            if (!read(name)) return false;
            if (!version.empty() && fs::exists(in(name), ec) && !unread(name)) versions_[name] = version;
        }
        return true;
    }

    bool unread(const std::string & name) const {
        return std::find(report_.unread.begin(), report_.unread.end(), name) != report_.unread.end();
    }

    // 个别文件读不到时记下来，其余的照常
    bool read(const std::string & name) {
        const Result r = fetch(name);
        if (r.error == Error::None) return true;
        if (r.error == Error::NotFound) {
            report_.gone.push_back(name);
            return true;
        }
        if (hopeless(r.error)) return fail(r);
        report_.unread.push_back(name);
        out_.failure = r;
        offline_ = r.error == Error::Network;    // 断网了：不再逐个等超时，先合并已经下载好的
        return true;
    }

    void rounds() {
        for (int i = 0; i < kMaxRounds; i++) {
            const Step s = core_.advance(plan_.run, report_);
            report_.gone.clear();
            out_.busy = s.busy;
            out_.moved = s.moved;
            out_.error = s.error;
            out_.blocked = s.blocked;
            if (s.busy || s.moved || !s.error.empty() || s.done()) return;
            if (offline_) return;
            if (!s.refetch.empty()) {
                for (const auto & name : s.refetch) {
                    versions_.erase(name);       // 下次也重新下载
                    report_.retried.push_back(name);
                    if (!read(name)) return;
                }
                continue;
            }
            bool changed = false;
            for (const auto & name : s.upload) {
                if (!upload(name, &changed)) return;
                if (changed) break;
            }
            for (const auto & name : s.erase) {
                if (changed) break;
                if (!erase(name, &changed)) return;
            }
        }
        fail({Error::Other, "too_many_rounds", 0});
    }

    // 上传前直接读一次远端的这个文件，与核心看过的不同就先交给核心判断（*changed），可能是克隆机写的
    bool upload(const std::string & name, bool * changed) {
        std::string data;
        if (!folder::read_file(dir_ / "out" / fs::u8path(name), &data)) return fail({Error::Other, "local_read", 0});
        // 平时同步时，这次任务开头刚读过本机的包，不再下载一遍
        if (task_.kind != Task::Sync || name != plan_.own || unread(name)) {
            if (const Result r = fetch(name, changed); r.error != Error::None && r.error != Error::NotFound) return fail(r);
            if (*changed) return true;
        }
        const Result r = call([&] { return store_.put(name, data); });
        versions_.erase(name);
        bool ignored = false;
        if (r.error != Error::None) {
            // 报错时可能已经写进去了，读回来看
            if (hopeless(r.error)) return fail(r);
            std::string now;
            if (fetch(name, &ignored).error == Error::None && folder::read_file(in(name), &now) && now == data) return true;
            return fail(r);
        }
        // 要据此删除别的文件、换码时，读回来确认。平时留到下次同步核对
        if (task_.kind != Task::Sync || name != plan_.own) {
            const Result back = fetch(name, &ignored);
            return back.error == Error::None ? true : fail(back);
        }
        return folder::write_file(in(name), data) || fail({Error::Other, "local_write", 0});
    }

    // 删除前再读一次：那台设备可能刚传了新内容
    bool erase(const std::string & name, bool * changed) {
        const Result before = fetch(name, changed);
        if (before.error != Error::None && before.error != Error::NotFound) return fail(before);
        if (before.error == Error::None) {
            if (*changed) return true;
            if (const Result r = call([&] { return store_.remove(name); }); r.error != Error::None) return fail(r);
        }
        std::error_code ec;
        fs::remove(in(name), ec);
        versions_.erase(name);
        report_.gone.push_back(name);
        *changed = false;
        return true;
    }

    void load_versions(const std::string & server) {
        std::string text;
        server_ = server;
        for (char & c : server_) if (c == '\n' || c == '\r') c = ' ';
        folder::read_file(dir_ / "remote.tsv", &text);
        bool head = true;
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find('\n', at), text.size()), tab = text.find('\t', at);
            if (head) {
                if (text.substr(at, end - at) != server_) break;   // 换了服务器：全部重新读
                head = false;
            } else if (tab < end) {
                versions_[text.substr(at, tab - at)] = text.substr(tab + 1, end - tab - 1);
            }
            at = end + 1;
        }
    }

    void save_versions() {
        std::string text = server_ + "\n";
        for (const auto & [name, v] : versions_)
            if (v.find_first_of("\t\r\n") == std::string::npos) text += name + "\t" + v + "\n";
        folder::write_file(dir_ / "remote.tsv", text);
    }

    Store & store_;
    CorePort & core_;
    const Task task_;
    const std::function<bool()> & cancelled_;
    Plan plan_;
    Report report_;
    Outcome out_;
    fs::path dir_;
    std::string server_;
    std::map<std::string, std::string> versions_;
    bool offline_ = false;
};

}  // namespace

Outcome run(Store & store, CorePort & core, const Task & task, const std::string & server, const std::function<bool()> & cancelled) {
    return Runner(store, core, task, cancelled).run(server);
}

const char * name_of(Error e) {
    switch (e) {
        case Error::None: return "";
        case Error::Auth: return "auth";
        case Error::Forbidden: return "forbidden";
        case Error::Unsupported: return "unsupported";
        case Error::NotFound: return "not_found";
        case Error::BadAddress: return "bad_address";
        case Error::Untrusted: return "untrusted";
        case Error::Network: return "network";
        case Error::Full: return "full";
        case Error::Busy: return "busy";
        case Error::Cancelled: return "cancelled";
        case Error::Other: break;
    }
    return "other";
}

Retry retry_after(const Result & failure, int failures) {
    const auto grow = [&](int first, int most) {
        int64_t s = first;
        for (int i = 1; i < failures && s < most; i++) s *= 2;
        return static_cast<int>(std::min<int64_t>(s, most));
    };
    switch (failure.error) {
        case Error::None: return {true, 0};
        case Error::Auth:
        case Error::Forbidden:
        case Error::Unsupported:
        case Error::BadAddress:
        case Error::Untrusted:
        case Error::Cancelled: return {false, 0};
        // 有的服务锁定期间再请求会延长锁定，没给时间时至少等 30 分钟
        case Error::Busy: return {true, failure.retry_after_s > 0 ? failure.retry_after_s : grow(30 * 60, 24 * 3600)};
        case Error::Full: return {true, grow(3600, 24 * 3600)};
        case Error::NotFound:
        case Error::Network:
        case Error::Other: break;
    }
    return {true, grow(5 * 60, 2 * 3600)};
}

std::vector<std::string> spaces_in(const std::vector<Entry> & entries) {
    std::set<std::string> found;
    std::string space;
    for (const auto & e : entries) if (parse_bundle_name(e.name, &space, nullptr)) found.insert(space);
    return {found.begin(), found.end()};
}

}  // namespace suzu::input::sync::remote
