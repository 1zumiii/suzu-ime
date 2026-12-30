// 离线同步：核对本机的包、合并别的设备的包、写出本机的包。
#include <algorithm>
#include <chrono>

#include "sync/folder_sync.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"

namespace suzu::input::sync {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxMarkers = 256;

bool listed(const std::vector<std::string> & v, const std::string & name) { return std::find(v.begin(), v.end(), name) != v.end(); }

// 内容的摘要，没有内容时为空。词频快照的文件头不算：里面的时刻会随合并、撤回变化，词条没变就是没变
std::string digest(int part, const std::string & text) {
    if (part == kMapping && text == "mapping-v1\n") return {};
    if (part != kWords) return text.empty() ? std::string() : folder::hash(text);
    size_t at = 0;
    while (at < text.size() && text[at] == '#') at = std::min(text.find('\n', at), text.size() - 1) + 1;
    return at >= text.size() ? std::string() : folder::hash(text.substr(at));
}

}  // namespace

// 改用一个新槽位。原来那个包是另一台克隆机写的，之后当作别的设备合并
void FolderSync::new_slot() {
    Space & cur = *s_.cur;
    std::error_code ec;
    fs::remove(out(cur.own()), ec);
    std::string slot = folder::random_id();
    if (slot.empty()) throw Stop{"没有可用的随机数"};
    cur.slot = std::move(slot);
    cur.seq = 0;
    cur.confirmed.clear();
    cur.markers.clear();
    s_.uploaded.clear();
    s_.dirty = true;
    wrote_ = false;
    save();
}

// 远端本机的包是不是自己写的。返回 false 表示要先重新下载
bool FolderSync::check_own(const Report & report, Step * step) {
    Space & cur = *s_.cur;
    const std::string name = cur.own();
    std::string data;
    if (!folder::read_file(in(name), &data)) {
        s_.uploaded.clear();                     // 远端没有：照常上传
        return true;
    }
    const std::string h = folder::hash(data);
    if (s_.uploaded == h && same(name)) return true;   // 上次已经核对过
    s_.uploaded.clear();
    Bundle b;
    switch (open_bundle(cur.key, cur.slot, data, &b)) {
        case Opened::Ok: {
            const auto it = std::find(cur.markers.begin(), cur.markers.end(), b.marker);
            if (it != cur.markers.end()) {       // 上传报错但其实已经写进去的也在这里认出来
                // 旧的标记留着：有的服务器会晚一步才给出新内容
                *it = cur.confirmed;
                if (it->empty()) cur.markers.erase(it);
                cur.confirmed = b.marker;
            } else if (b.marker != cur.confirmed) {
                new_slot();
                return true;
            }
            cur.seq = std::max(cur.seq, b.seq);
            if (same(name)) {
                s_.uploaded = h;
                using namespace std::chrono;
                s_.last_upload_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
            }
            return true;
        }
        case Opened::Newer:                      // 本机写不出更高的版本
            new_slot();
            return true;
        case Opened::Damaged:
            // 这个槽位只有本机写。再下载一次仍然不对，就是远端那份坏了，直接重新上传
            if (listed(report.retried, name)) return true;
            step->refetch.push_back(name);
            return false;
    }
    return true;
}

void FolderSync::merge_space(Space & space, const Report & report, Step * step) {
    std::vector<std::string> slots;
    std::error_code ec;
    for (const auto & e : fs::directory_iterator(dir_ / "in", ec)) {
        std::string id, slot;
        if (parse_bundle_name(e.path().filename().u8string(), &id, &slot) && id == space.key.id &&
            (&space != &*s_.cur || slot != space.slot)) slots.push_back(slot);
    }
    std::sort(slots.begin(), slots.end());
    for (size_t i = 0; i < slots.size(); i++) {
        if (emit_) emit_("offline_progress", "{\"done\":" + std::to_string(i) + ",\"total\":" + std::to_string(slots.size()) + "}");
        merge_file(space, slots[i], report, step);
    }
}

void FolderSync::merge_file(Space & space, const std::string & slot, const Report & report, Step * step) {
    const std::string name = bundle_name(space.key.id, slot);
    std::string data;
    if (!folder::read_file(in(name), &data)) return;
    SlotRecord & r = space.slots[slot];
    if (!r.merged[kWords].empty() && words_tick_ < r.words_tick) r.merged[kWords].clear();
    const std::string h = folder::hash(data);
    // 本机要收、而且还没并入的
    const auto wants = [&](size_t i) { return s_.on[i] && !r.have[i].empty() && r.have[i] != r.merged[i]; };
    if (h == r.hash && !wants(0) && !wants(1) && !wants(2) && !wants(3)) {
        r.trouble.clear();
        return;
    }
    const auto bad = bad_.find(name);
    if (bad != bad_.end() && bad->second == h) return;

    Bundle b;
    const Opened opened = open_bundle(space.key, slot, data, &b);
    if (opened != Opened::Ok || b.seq < r.seq) {
        if (opened == Opened::Damaged) {
            // 可能只是读到了传了一半的包：重新下载一次，还不行就等下次
            if (!listed(report.retried, name)) {
                step->refetch.push_back(name);
                return;
            }
            r.trouble = "damaged";
        } else if (opened == Opened::Newer) {
            r.trouble = "newer";
            if (!b.name.empty()) {
                r.device = b.device;
                r.name = b.name;
                r.platform = b.platform;
            }
        } else {
            r.trouble = "rollback";              // 服务器退回了旧包
        }
        bad_[name] = h;
        return;
    }
    bad_.erase(name);
    r.seq = b.seq;
    r.hash = h;
    r.device = b.device;
    r.name = b.name;
    r.platform = b.platform;
    r.time_ms = b.time_ms;
    r.trouble.clear();
    for (size_t i = 0; i < kParts; i++) r.have[i] = digest(static_cast<int>(i), b.parts[i]);
    for (size_t i = 0; i < kParts; i++) {
        if (!wants(i)) continue;
        std::string err;
        if (exchange(static_cast<int>(i), &b.parts[i], nullptr, &err)) {
            r.merged[i] = r.have[i];
            r.carried = false;
            if (i == kWords) r.words_tick = words_tick_;
        } else {
            r.trouble = "content";               // 其余几类照常合并，这一类下次再试
        }
    }
    save();
}

// 取出并入前的内容，与上次的摘要不同就是本机有新改动
bool FolderSync::exchange(int part, const std::string * remote, std::string * after, std::string * err) {
    std::string before, now;
    bool ok = false;
    switch (part) {
        case kWords: ok = host_.exchange_words(remote, &before, &now, &words_tick_, err); break;
        case kCold:
            host_.with_cold_file([&] {
                bool changed = false;
                ok = exchange_cold_state(user_dir_, remote, &before, &now, &changed, err);
                return changed;                  // 状态表没写成时词表也可能已经换了，照样要刷新
            });
            break;
        case kRecent: ok = exchange_recent_words(user_dir_, remote, &before, &now, nullptr, err); break;
        case kMapping: ok = exchange_mapping(user_dir_, remote, &before, &now, err); break;
        default: break;
    }
    if (!ok) return false;
    std::string & base = s_.base[static_cast<size_t>(part)];
    if (digest(part, before) != base) s_.dirty = true;
    base = digest(part, now);
    if (after) *after = base.empty() ? std::string() : std::move(now);
    return true;
}

bool FolderSync::take(Contents * out, std::string * err) {
    for (int i = 0; i < kParts; i++)
        if (s_.on[static_cast<size_t>(i)] && !exchange(i, nullptr, &(*out)[static_cast<size_t>(i)], err)) return false;
    return true;
}

// base 就是 contents 的摘要，两者取自同一份内容
void FolderSync::write_bundle(Space & space, const Contents & contents) {
    Bundle b;
    b.device = me_.id;
    b.name = me_.name;
    b.platform = me_.platform;
    b.seq = ++space.seq;
    b.marker = folder::random_id();
    using namespace std::chrono;
    b.time_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    b.parts = contents;
    const std::string data = b.marker.empty() ? std::string() : seal_bundle(space.key, space.slot, b);
    if (data.empty()) throw Stop{"写不出同步包"};
    // 先记下标记再写包：上传后哪怕没来得及记录，也认得出是自己写的
    space.markers.push_back(b.marker);
    if (space.markers.size() > kMaxMarkers) space.markers.erase(space.markers.begin());
    save();
    put(out(space.own()), data);
}

}  // namespace suzu::input::sync
