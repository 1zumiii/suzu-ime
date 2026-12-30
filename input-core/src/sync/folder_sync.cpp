#include "sync/folder_sync.h"

#include <chrono>
#include <thread>
#include <utility>
#include <vector>

#include "util/json_lite.h"

namespace suzu::input::sync {

namespace fs = std::filesystem;

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string b(bool v) { return v ? "true" : "false"; }

fs::path place(const std::string & user_dir, const std::string & private_dir) {
    return private_dir.empty() ? fs::u8path(user_dir) / "suzu_sync" / "offline" : fs::u8path(private_dir);
}

}  // namespace

FolderSync::FolderSync(std::string user_dir, std::string private_dir, FolderDevice me, FolderHost & host, std::shared_ptr<SessionGate> gate,
                       Emit emit)
    : user_dir_(std::move(user_dir)), dir_(place(user_dir_, private_dir)), me_(std::move(me)), host_(host), gate_(std::move(gate)),
      emit_(std::move(emit)) {
    broken_ = folder::load_state(dir_ / "state.tsv", &s_) == folder::Loaded::Broken;
    publish();
}

FolderSync::~FolderSync() {
    std::unique_lock<std::mutex> lk(workers_mu_);
    workers_cv_.wait(lk, [this] { return workers_ == 0; });
}

void FolderSync::publish() {
    std::lock_guard<std::mutex> lk(view_mu_);
    view_ = s_;
}

void FolderSync::save() {
    if (before_write && !before_write("state")) throw Stop{"中断"};
    if (!folder::save_state(dir_ / "state.tsv", s_)) throw Stop{"写不进同步记录"};
    publish();
}

void FolderSync::put(const fs::path & p, const std::string & data) {
    if (before_write && !before_write("file")) throw Stop{"中断"};
    if (!folder::write_file(p, data)) throw Stop{"写不进同步目录"};
}

bool FolderSync::same(const std::string & name) const {
    std::string a, c;
    return folder::read_file(in(name), &a) && folder::read_file(out(name), &c) && a == c;
}

// 换到一个空间：清掉上一个空间的文件与合并记录，留下类别开关和等着清理的旧空间
void FolderSync::enter(Space space) {
    std::error_code ec;
    const fs::path file = dir_ / "state.tsv";
    if (broken_) fs::rename(file, dir_ / "state.tsv.broken", ec);
    FolderState next;
    next.on = s_.on;
    next.old = std::move(s_.old);
    next.cur = std::move(space);
    next.dirty = true;
    s_ = std::move(next);
    broken_ = false;
    run_++;                                      // 旧任务作废
    bad_.clear();
    save();
    fs::remove_all(dir_ / "in", ec);
    fs::remove_all(dir_ / "out", ec);
}

FolderSync::Status FolderSync::create() {
    std::unique_lock<std::mutex> lk(op_mu_, std::try_to_lock);
    if (!lk) return Status::Busy;
    if (s_.cur && !s_.moved) return Status::Already;
    Space v;
    v.code = make_space_code();
    v.slot = folder::random_id();
    if (v.slot.empty() || !derive_space(v.code, &v.key)) return Status::Failed;
    const FolderState before = s_;
    try {
        enter(std::move(v));
    } catch (const Stop &) {
        s_ = before;
        return Status::Failed;
    }
    return Status::Ok;
}

FolderSync::Status FolderSync::join(const std::string & code) {
    std::unique_lock<std::mutex> lk(op_mu_, std::try_to_lock);
    if (!lk) return Status::Busy;
    Space v;
    if (!normalize_space_code(code, &v.code) || !derive_space(v.code, &v.key)) return Status::Invalid;
    if (s_.cur && s_.cur->key.id == v.key.id) return s_.moved ? Status::Invalid : Status::Already;
    for (const auto & o : s_.old)
        if (o.key.id == v.key.id) return Status::Invalid;
    v.slot = folder::random_id();
    if (v.slot.empty()) return Status::Failed;
    folder::recall_slot(dir_ / "slots.tsv", &v);
    const FolderState before = s_;
    try {
        enter(std::move(v));
    } catch (const Stop &) {
        s_ = before;
        return Status::Failed;
    }
    return Status::Ok;
}

FolderSync::Status FolderSync::leave() {
    std::unique_lock<std::mutex> lk(op_mu_, std::try_to_lock);
    if (!lk) return Status::Busy;
    std::error_code ec;
    if (s_.cur) folder::remember_slot(dir_ / "slots.tsv", *s_.cur);   // 没记下也照样停用
    if (!fs::remove(dir_ / "state.tsv", ec) && ec) return Status::Failed;
    fs::remove_all(dir_ / "in", ec);
    fs::remove_all(dir_ / "out", ec);
    for (const char * name : {"remote.tsv", "state.tsv.broken"}) fs::remove(dir_ / name, ec);
    s_ = {};
    broken_ = false;
    run_++;
    bad_.clear();
    publish();
    return Status::Ok;
}

std::string FolderSync::code() {
    std::lock_guard<std::mutex> lk(view_mu_);
    return view_.cur ? view_.cur->code : std::string();
}

FolderSync::Status FolderSync::set_parts(const std::string & text) {
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(text, &kv, &err)) return Status::Invalid;
    std::unique_lock<std::mutex> lk(op_mu_, std::try_to_lock);
    if (!lk) return Status::Busy;
    if (!s_.cur) return Status::NotJoined;
    const FolderState before = s_;
    for (const auto & [k, v] : kv)
        for (size_t i = 0; i < kParts; i++) {
            if (k != kPartNames[i] || v.kind != json::Value::Bool || s_.on[i] == v.b) continue;
            s_.on[i] = v.b;
            s_.base[i].clear();
            s_.dirty = true;                     // 重写本机的包，关掉的不再包含在内
        }
    try {
        save();
    } catch (const Stop &) {
        s_ = before;
        return Status::Failed;
    }
    return Status::Ok;
}

std::string FolderSync::status_json() {
    FolderState s;
    bool busy;
    {
        std::lock_guard<std::mutex> lk(view_mu_);
        s = view_;
        busy = busy_;
    }
    if (!s.cur) return std::string("{\"joined\":false,\"broken\":") + b(broken_) + "}";
    std::string mine;
    const bool pending = s.dirty || !folder::read_file(out(s.cur->own()), &mine) || folder::hash(mine) != s.uploaded;
    bool trouble = false;
    std::string devices = "[{\"slot\":" + json::quote(s.cur->slot) + ",\"self\":true,\"id\":" + json::quote(me_.id) + ",\"name\":" +
                          json::quote(me_.name) + ",\"platform\":" + json::quote(me_.platform) + ",\"time_ms\":" +
                          std::to_string(s.last_upload_ms) + ",\"trouble\":\"\",\"unmerged\":[],\"old\":false}";
    const auto add = [&](const Space & space, bool old) {
        for (const auto & [slot, r] : space.slots) {
            if (!old && !r.trouble.empty()) trouble = true;
            std::string unmerged;
            for (size_t i = 0; i < kParts; i++)
                if (!r.have[i].empty() && r.have[i] != r.merged[i]) unmerged += (unmerged.empty() ? "" : ",") + json::quote(kPartNames[i]);
            devices += ",{\"slot\":" + json::quote(slot) + ",\"self\":false,\"id\":" + json::quote(r.device) + ",\"name\":" + json::quote(r.name) +
                       ",\"platform\":" + json::quote(r.platform) + ",\"time_ms\":" + std::to_string(r.time_ms) + ",\"trouble\":" +
                       json::quote(r.trouble) + ",\"unmerged\":[" + unmerged + "],\"old\":" + b(old) + "}";
        }
    };
    add(*s.cur, false);
    for (const auto & o : s.old) add(o, true);
    const char * state = s.moved ? "moved" : pending || !s.error.empty() ? "waiting" : trouble ? "partial" : "ok";
    std::string o = std::string("{\"joined\":true,\"state\":\"") + state + "\",\"busy\":" + b(busy) + ",\"pending\":" + b(pending) +
                    ",\"rotating\":" + b(s.next.has_value()) + ",\"old_spaces\":" + std::to_string(s.old.size()) + ",\"moved_by\":" +
                    json::quote(s.moved_by) + ",\"error\":" + json::quote(s.error) + ",\"last_check_ms\":" + std::to_string(s.last_check_ms) +
                    ",\"last_upload_ms\":" + std::to_string(s.last_upload_ms);
    for (size_t i = 0; i < kParts; i++) o += std::string(",\"") + kPartNames[i] + "\":" + b(s.on[i]);
    return o + ",\"devices\":" + devices + "]}";
}

FolderSync::Status FolderSync::begin(const Task & task, Plan * plan) {
    std::unique_lock<std::mutex> lk(op_mu_, std::try_to_lock);
    if (!lk) return Status::Busy;
    if (broken_) return Status::Failed;
    if (!s_.cur) return Status::NotJoined;
    if (s_.moved) return Status::Moved;
    task_ = task;
    wrote_ = wrote_next_ = false;
    *plan = {};
    plan->run = ++run_;
    plan->dir = dir_.u8string();
    plan->moved = moved_name(s_.cur->key.id);
    plan->own = s_.cur->own();
    const auto know = [&](const Space & space) {
        plan->spaces.push_back(space.key.id);
        for (const auto & [slot, r] : space.slots) plan->known.push_back(bundle_name(space.key.id, slot));
    };
    know(*s_.cur);
    if (task.kind == Task::CleanOld) for (const auto & o : s_.old) know(o);
    std::error_code ec;
    fs::create_directories(dir_ / "in", ec);
    fs::create_directories(dir_ / "out", ec);
    return ec ? Status::Failed : Status::Ok;
}

Step FolderSync::advance(uint64_t run, const Report & report) {
    const auto pass = gate_->try_enter();
    if (pass) return advance_held(run, report);
    Step v;
    v.busy = true;
    return v;
}

FolderSync::Status FolderSync::start_advance(uint64_t run, const Report & report) {
    auto pass = gate_->try_enter();
    if (!pass) return Status::Busy;
    {
        std::lock_guard<std::mutex> lk(workers_mu_);
        workers_++;
    }
    std::thread([this, run, report, pass = std::move(pass)]() mutable {
        const Step v = advance_held(run, report);
        { auto done = std::move(pass); }         // 先放开，收到事件就能接着做下一步
        std::string body = to_json(v);
        if (emit_) emit_("offline_step", "{\"run\":" + std::to_string(run) + "," + body.substr(1));
        std::lock_guard<std::mutex> lk(workers_mu_);
        workers_--;
        workers_cv_.notify_all();
    }).detach();
    return Status::Ok;
}

Step FolderSync::advance_held(uint64_t run, const Report & report) {
    std::lock_guard<std::mutex> lk(op_mu_);
    Step v;
    if (!s_.cur || run != run_) {
        v.error = "已经开始了新的同步";
        return v;
    }
    const auto busy = [this](bool on) {
        std::lock_guard<std::mutex> hold(view_mu_);
        busy_ = on;
    };
    busy(true);
    try {
        step(report, &v);
        if (v.done() && v.error.empty() && !v.moved && report.unread.empty()) {
            s_.last_check_ms = now_ms();
            s_.error.clear();
        }
        if (!v.error.empty()) s_.error = v.error;
        save();
    } catch (const Stop & e) {
        // 内存里的可能比文件新：以文件为准，下次从落盘的状态接着做
        v = {};
        v.error = e.why;
        FolderState again;
        if (folder::load_state(dir_ / "state.tsv", &again) == folder::Loaded::Ok) s_ = std::move(again);
        s_.error = e.why;
        publish();
    }
    busy(false);
    return v;
}

void FolderSync::end(uint64_t run, const std::string & error) {
    std::lock_guard<std::mutex> lk(op_mu_);
    if (run != run_ || !s_.cur || s_.error == error) return;
    s_.error = error;
    try {
        save();
    } catch (const Stop &) {
        publish();
    }
}

}  // namespace suzu::input::sync
