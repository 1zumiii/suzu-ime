#include "dicts/deploy.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "dicts/user_dicts.h"

namespace suzu::input::dicts {

namespace {

namespace fs = std::filesystem;

std::atomic<RimeSessionId> g_probe_session{0};

fs::path full_check_marker(const std::string & user_dir) {
    return fs::u8path(user_dir) / "suzu_dicts" / "full_check.txt";
}

// 在临时会话里按样例词的全拼查候选，至少查到一个才算能正常加载
bool probe(RimeApi * api, const Pending & p, const std::string & schema, std::string * why) {
    if (p.pack.empty() || p.samples.empty()) return true;
    RimeSessionId s = api->create_session();
    if (!s) { *why = "session_failed"; return false; }
    g_probe_session.store(s, std::memory_order_release);
    bool ok = false;
    if (!api->select_schema(s, schema.c_str())) {
        *why = "schema_failed";
    } else {
        for (const auto & [word, code] : p.samples) {
            api->clear_composition(s);
            api->simulate_key_sequence(s, code.c_str());
            RimeCandidateListIterator it = {0};
            if (api->candidate_list_begin(s, &it)) {
                for (int k = 0; k < 100 && api->candidate_list_next(&it); k++) {
                    if (it.candidate.text && word == it.candidate.text) { ok = true; break; }
                }
                api->candidate_list_end(&it);
            }
            if (ok) break;
        }
        api->clear_composition(s);
        if (!ok) *why = "lookup_failed";
    }
    api->destroy_session(s);
    g_probe_session.store(0, std::memory_order_release);
    return ok;
}

}  // namespace

bool consume_full_check(const std::string & user_dir) {
    std::error_code ec;
    return fs::remove(full_check_marker(user_dir), ec);
}

bool prepare(const std::string & user_dir) {
    recover(user_dir);
    const bool installed = install_next(user_dir, nullptr);
    const bool forced = consume_full_check(user_dir);
    return installed || forced;
}

VerifyResult verify_after_deploy(RimeApi * api, const std::string & user_dir, const std::string & schema,
                                 std::mutex * rime_mu) {
    Pending p;
    if (!api || !read_pending(user_dir, &p)) return VerifyResult::None;
    for (int i = 0; i < 1200 && api->is_maintenance_mode(); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::string why;
    bool ok = !api->is_maintenance_mode() || (why = "maintenance_timeout", false);
    if (ok) ok = check_artifact(user_dir, p, &why);
    if (ok) {
        if (rime_mu) {
            std::lock_guard<std::mutex> lock(*rime_mu);
            ok = probe(api, p, schema, &why);
        } else {
            ok = probe(api, p, schema, &why);
        }
    }
    if (ok) {
        commit_pending(user_dir);
        return VerifyResult::Committed;
    }
    if (!rollback_pending(user_dir, why)) return VerifyResult::Failed;
    // 回滚后的补丁可能和刚装的那份在同一秒写下：下次部署必须完整检查，才会重编回旧词库
    std::ofstream(full_check_marker(user_dir), std::ios::binary | std::ios::trunc) << why << "\n";
    return VerifyResult::RolledBack;
}

bool is_probe_session(RimeSessionId session_id) {
    return session_id != 0 && session_id == g_probe_session.load(std::memory_order_acquire);
}

const char * verify_result_name(VerifyResult r) {
    switch (r) {
        case VerifyResult::None: return "none";
        case VerifyResult::Committed: return "committed";
        case VerifyResult::RolledBack: return "rolled_back";
        case VerifyResult::Failed: return "failed";
    }
    return "none";
}

}  // namespace suzu::input::dicts
