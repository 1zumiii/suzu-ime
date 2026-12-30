// 离线同步：一步的流程，以及更换同步码、清理旧文件和旧设备。
#include <algorithm>

#include "sync/folder_sync.h"

namespace suzu::input::sync {

namespace fs = std::filesystem;

namespace {

constexpr char kUnread[] = "有设备的内容还没读到，请稍后再试";

}  // namespace

// 每一类都已并入。all_parts：本机关掉的类别也要算，它们不会被合并
bool FolderSync::settled(const SlotRecord & r, bool all_parts) const {
    if (!r.trouble.empty() && r.trouble != "rollback") return false;
    for (size_t i = 0; i < kParts; i++)
        if ((all_parts || s_.on[i]) && !r.have[i].empty() && r.have[i] != r.merged[i]) return false;
    return true;
}

// 有内容并入了本机，但本机的包写于这之前
bool FolderSync::uncarried(const Space & space) const {
    return std::any_of(space.slots.begin(), space.slots.end(), [&](const auto & e) {
        return !e.second.carried && std::any_of(e.second.merged.begin(), e.second.merged.end(), [](const auto & m) { return !m.empty(); });
    });
}

void FolderSync::step(const Report & report, Step * v) {
    std::string data, who;
    if (folder::read_file(in(moved_name(s_.cur->key.id)), &data) && open_moved(s_.cur->key, data, &who)) {
        s_.moved = v->moved = true;
        s_.moved_by = who;
        s_.next.reset();                         // 别的设备已经换过，这边不再换一次
        return;
    }
    for (const auto & name : report.gone) {
        std::string id, slot;
        if (!parse_bundle_name(name, &id, &slot)) continue;
        std::error_code ec;
        fs::remove(in(name), ec);
        if (id == s_.cur->key.id) {
            s_.cur->slots.erase(slot);
            if (task_.kind == Task::RemoveDevice && slot == task_.slot) task_ = {};   // 要删的已经没有了
        }
        for (auto & o : s_.old) if (id == o.key.id) o.slots.erase(slot);
    }
    std::string err;
    if (!host_.exchange_words(nullptr, nullptr, nullptr, &words_tick_, &err)) {
        v->error = err.empty() ? "读不到本机的词频" : err;
        return;
    }
    const bool own_ready = check_own(report, v);
    merge_space(*s_.cur, report, v);
    if (task_.kind == Task::CleanOld) for (auto & o : s_.old) merge_space(o, report, v);
    save();
    if (!own_ready || !v->refetch.empty()) return;

    // 要删掉别的包时，先让本机的包带上它们的内容
    const auto target = s_.cur->slots.find(task_.slot);
    bool carry = task_.kind == Task::RemoveDevice && target != s_.cur->slots.end() && !target->second.carried;
    if (task_.kind == Task::CleanOld) for (const auto & o : s_.old) carry = carry || uncarried(o);
    Contents contents;
    if (!wrote_ || carry) {
        if (!take(&contents, &err)) {
            v->error = err.empty() ? "读不到本机的内容" : err;
            return;
        }
        std::error_code ec;
        if (s_.dirty || carry || !fs::exists(out(s_.cur->own()), ec)) {
            s_.dirty = true;
            write_bundle(*s_.cur, contents);
            wrote_ = true;
            s_.dirty = false;
            for (auto & e : s_.cur->slots) e.second.carried = true;
            for (auto & o : s_.old) for (auto & e : o.slots) e.second.carried = true;
        }
        save();
    }
    const std::string own = s_.cur->own();
    if (!same(own)) v->upload.push_back(own);

    if (task_.kind == Task::Rotate || s_.next) rotate(report, v);
    leave_marks(v);
    if (task_.kind == Task::CleanOld) clean_old(report, v);
    if (task_.kind == Task::RemoveDevice) remove_device(report, v);
}

void FolderSync::rotate(const Report & report, Step * v) {
    if (s_.next && same(s_.next->own())) {
        finish_rotation();
        task_ = {};
        v->upload.clear();                       // 旧空间不再上传
        return;
    }
    // 旧空间里的内容要先全部合并到本机
    if (!report.unread.empty()) {
        if (task_.kind == Task::Rotate) v->error = kUnread;
        return;
    }
    const bool force = task_.force || s_.next_force;
    for (const auto & [slot, r] : s_.cur->slots) if (!settled(r, false)) v->blocked.push_back(slot);
    if (!v->blocked.empty() && !force) return;
    v->blocked.clear();
    if (!s_.next) {
        Space n;
        n.code = make_space_code();
        n.slot = folder::random_id();
        if (n.slot.empty() || !derive_space(n.code, &n.key)) throw Stop{"没有可用的随机数"};
        s_.next = std::move(n);
    }
    s_.next_force = force;
    save();                                      // 新码先存下来，再用它写包
    std::error_code ec;
    if (!wrote_next_ || !fs::exists(out(s_.next->own()), ec)) {
        Contents contents;
        std::string err;
        if (!take(&contents, &err)) {
            v->error = err.empty() ? "读不到本机的内容" : err;
            return;
        }
        s_.next_base = s_.base;
        write_bundle(*s_.next, contents);
        wrote_next_ = true;
    }
    v->upload.push_back(s_.next->own());
}

// 新包已经传上去：换到新空间，旧的留着等用户清理
void FolderSync::finish_rotation() {
    Space old = std::move(*s_.cur);
    const std::string own = old.own();
    SlotRecord mine;
    mine.seq = old.seq;
    mine.device = me_.id;
    mine.name = me_.name;
    mine.platform = me_.platform;
    mine.time_ms = s_.last_upload_ms;
    mine.carried = true;
    std::string data;
    if (folder::read_file(out(own), &data)) mine.hash = folder::hash(data);   // 内容本来就在本机，清理时不用再合并
    old.slots[old.slot] = std::move(mine);
    old.markers.clear();
    s_.cur = std::move(s_.next);
    s_.next.reset();
    s_.next_force = false;
    s_.base = s_.next_base;                      // 之后的改动与新包里的内容比
    s_.next_base = {};
    s_.dirty = false;
    std::vector<std::string> names{own};
    for (const auto & e : old.slots) names.push_back(bundle_name(old.key.id, e.first));
    s_.old.push_back(std::move(old));
    save();
    std::error_code ec;
    fs::remove(out(own), ec);
    for (const auto & n : names) fs::remove(in(n), ec);   // 清理前会重新下载
    check_own({}, nullptr);
}

// 换码标记一直留在旧空间，很久没开机的设备回来后看到它就停下
void FolderSync::leave_marks(Step * v) {
    for (auto & o : s_.old) {
        if (o.marked) continue;
        const std::string name = moved_name(o.key.id);
        std::string data, who;
        if (folder::read_file(in(name), &data) && open_moved(o.key, data, &who)) {
            o.marked = true;
            continue;
        }
        std::error_code ec;
        if (!fs::exists(out(name), ec)) {
            const std::string mark = seal_moved(o.key, me_.name);
            if (mark.empty()) throw Stop{"没有可用的随机数"};
            put(out(name), mark);
        }
        v->upload.push_back(name);
    }
}

void FolderSync::clean_old(const Report & report, Step * v) {
    if (!report.unread.empty()) {
        v->error = kUnread;
        return;
    }
    for (const auto & o : s_.old)
        for (const auto & [slot, r] : o.slots) if (!settled(r, true)) v->blocked.push_back(slot);
    if (!v->blocked.empty() && !task_.force) return;
    v->blocked.clear();
    if (!v->upload.empty()) return;              // 本机的包和换码标记确认传上去了才删
    for (auto it = s_.old.begin(); it != s_.old.end();) {
        for (const auto & e : it->slots) v->erase.push_back(bundle_name(it->key.id, e.first));
        if (!it->slots.empty()) {
            ++it;
            continue;
        }
        std::error_code ec;
        fs::remove(in(moved_name(it->key.id)), ec);
        fs::remove(out(moved_name(it->key.id)), ec);
        it = s_.old.erase(it);                   // 都删掉了，丢弃旧码
    }
}

void FolderSync::remove_device(const Report & report, Step * v) {
    const auto it = s_.cur->slots.find(task_.slot);
    const std::string name = bundle_name(s_.cur->key.id, task_.slot);
    if (it == s_.cur->slots.end()) {
        v->error = "没有这台设备的同步包";
        return;
    }
    if (!report.unread.empty()) {
        v->error = kUnread;
        return;
    }
    if (!settled(it->second, true) && !task_.force) {
        v->blocked.push_back(task_.slot);
        return;
    }
    if (v->upload.empty()) v->erase.push_back(name);
}

}  // namespace suzu::input::sync
