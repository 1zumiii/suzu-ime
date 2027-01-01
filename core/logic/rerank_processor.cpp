// 原 ai_rerank_processor.lua（原项目 zhanghaozhecn/rime-llm-rerank，署名许可）与 ai_rerank_app_ctx.lua。
// 处理器：维护本会话上屏的词作为上文；每次按键后异步预解码；编辑键后清上文；把方案的 llm_rerank 配置下发给核心。
// 纠错记忆默认开启（recent_choices.tsv）。选词统计、训练语料、回放数据与输入事件流默认关闭，
// 用户目录里有对应的 .enabled 文件才写，全部只留本机：
//   select_stats.tsv（纯数字）、select_corpus.tsv 与 select_replay.jsonl（明文，难例全记、锚点按 select_anchor_rate 抽样）。
// 与 Lua 版的差别：上文历史按会话各存一份（Lua 里所有输入框共用一份）。
#include "logic/rerank_processor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <utility>

#include "logic/clock.h"
#include "logic/context_text.h"
#include "logic/files.h"
#include "logic/json.h"
#include "logic/rerank_filter.h"
#include "logic/select_info.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {

// 模型配置按方案下发（核心是单例，以当前会话的方案为准）
std::optional<std::string> g_applied_schema;
std::optional<std::string> g_applied_selection;
bool g_applied_selection_set = false;
std::string g_applied_active;   // 下发时设置程序里选中的模型（模型|词表），切换模型后据此重新下发
std::string g_applied_pleroma;  // 下发时的组合推理设置（见 read_pleroma），改了模型或权重后据此重新下发

// 组合推理（Pleroma）：设置程序写在用户目录的 suzu_pleroma.yaml，经覆盖层热更新（不用重新部署）。
// 开启且两个模型与词表都在时，模型 A 取代上面选中的模型，再加上模型 B 与权重；否则与原来完全相同
struct PleromaCfg {
    bool on = false;
    bool single = false;   // 单独使用模型库里的一个模型（mode: single）：只有模型 A，没有组合
    std::string model_a, vocab_a, model_b, vocab_b;
    double weight_a = 1.0;
    int schedule = 1;
    std::string refiner;   // 精排模型，可以没有
    std::optional<double> refine_weight;   // 精排占多少，没写时用核心的默认值
    std::string sig;   // 以上各项拼成的签名，变了才重新下发
};

PleromaCheck & pleroma_check() {
    static PleromaCheck f;
    return f;
}

PleromaRefineDefault & pleroma_refine_default() {
    static PleromaRefineDefault f;
    return f;
}

// 选择里的文件现在能不能加载：装了检查就用它，否则只看文件在不在
bool pleroma_loadable(const std::string & ud, const PleromaCfg & p, const RuntimeOverrides::Snapshot & snapshot) {
    if (!p.on) return false;
    if (const auto & f = pleroma_check()) return f(ud, snapshot);
    return file_exists(p.model_a) && file_exists(p.vocab_a) &&
           (p.single || (file_exists(p.model_b) && file_exists(p.vocab_b)));
}

// 硬件加速（ime-188）：设置项 suzu_ai/hw_accel，经覆盖层热更新；改了就重新下发配置（核心按新设置重新加载模型）
constexpr char kHwAccelSetting[] = "suzu_ai/hw_accel";
bool read_hw_accel(const SessionHost & host) {
    auto & ov = shared().overrides;
    if (!host.user_dir().empty()) ov.refresh(host.user_dir());
    OverlayConfigReader overlay(host.config(), ov.snapshot());
    return overlay.get_bool(kHwAccelSetting).value_or(false);
}
std::optional<bool> g_applied_hw_accel;

PleromaCfg read_pleroma(const std::string & ud, RuntimeOverrides::Snapshot * selection = nullptr) {
    PleromaCfg p;
    if (ud.empty()) return p;
    auto & ov = shared().overrides;
    ov.refresh(ud);   // 距上次检查不足轮询间隔时不碰磁盘
    auto snap = ov.snapshot();
    auto get = [&](const char * k) -> std::string {
        auto it = snap.values.find(k);
        return it == snap.values.end() ? std::string() : it->second;
    };
    const std::string on = get("pleroma/enabled");
    if (on != "true" && on != "1") return p;
    if (get("pleroma/mode") == "single") {
        p.single = true;
        p.model_a = get("pleroma/model_s");
        p.vocab_a = get("pleroma/vocab_s");
        p.on = !p.model_a.empty() && !p.vocab_a.empty();
        if (p.on) p.sig = "single|" + p.model_a + "|" + p.vocab_a;
    } else {
        p.model_a = get("pleroma/model_a");
        p.vocab_a = get("pleroma/vocab_a");
        p.model_b = get("pleroma/model_b");
        p.vocab_b = get("pleroma/vocab_b");
        const std::string w = get("pleroma/weight_a"), s = get("pleroma/schedule");
        if (!w.empty()) p.weight_a = std::min(1.0, std::max(0.0, std::atof(w.c_str())));
        if (!s.empty()) p.schedule = std::atoi(s.c_str());
        p.on = !p.model_a.empty() && !p.vocab_a.empty() && !p.model_b.empty() && !p.vocab_b.empty();
        if (p.on) {
            char b[48];
            std::snprintf(b, sizeof b, "|%.4f|%d", p.weight_a, p.schedule);
            p.sig = p.model_a + "|" + p.vocab_a + "|" + p.model_b + "|" + p.vocab_b + b;
            p.refiner = get("pleroma/refiner");
            if (!file_exists(p.refiner)) p.refiner.clear();
            if (!p.refiner.empty()) {
                const std::string r = get("pleroma/refine_weight");
                if (!r.empty()) p.refine_weight = std::min(1.0, std::max(0.0, std::atof(r.c_str())));
                else if (const auto & f = pleroma_refine_default()) p.refine_weight = f(get("pleroma/id_a"), get("pleroma/id_b"));
                p.sig += "|" + p.refiner + "|" + (p.refine_weight ? std::to_string(*p.refine_weight) : std::string());
            }
        }
    }
    if (selection) *selection = std::move(snap);
    return p;
}

// 从设置程序写的 suzu_active_model.json 里取一个字符串字段。文件由 input-core 的
// json_lite::quote 写出：只转义引号、反斜杠和控制字符，中文原样保留。
std::string active_model_field(const std::string & text, const std::string & key) {
    const std::string pat = "\"" + key + "\"";
    size_t p = text.find(pat);
    if (p == std::string::npos) return {};
    p = text.find(':', p + pat.size());
    if (p == std::string::npos) return {};
    p = text.find('"', p + 1);
    if (p == std::string::npos) return {};
    std::string out;
    for (size_t i = p + 1; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') return out;
        if (c != '\\' || i + 1 >= text.size()) { out.push_back(c); continue; }
        const char e = text[++i];
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u':   // 只会出现 \u00XX 形式的控制字符
                if (i + 4 < text.size()) {
                    out.push_back(static_cast<char>(std::strtol(text.substr(i + 1, 4).c_str(), nullptr, 16)));
                    i += 4;
                }
                break;
            default: out.push_back(e); break;   // \" \\ \/
        }
    }
    return {};   // 字符串没有闭合
}

// Windows 的设置程序切换模型时写 <用户目录>/suzu_active_model.json，模型放在用户目录外的
// models 目录。读出其中模型与词表都存在的路径；没有这个文件或文件不全时返回 false。
bool read_active_model(const std::string & ud, std::string * model, std::string * vocab) {
    std::FILE * f = std::fopen((ud + "/suzu_active_model.json").c_str(), "rb");
    if (!f) return false;
    std::string text;
    char buf[1024];
    size_t n;
    while (text.size() < 64 * 1024 && (n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    std::fclose(f);
    const std::string m = active_model_field(text, "model_path");
    const std::string v = active_model_field(text, "vocab_path");
    if (m.empty() || v.empty() || !file_exists(m) || !file_exists(v)) return false;
    *model = m;
    *vocab = v;
    return true;
}

std::string date_now(const char * fmt) {
    std::time_t t = static_cast<std::time_t>(now_sec());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

bool is_w_dash(const std::string & s) {   // ^[%w_%-]+$
    if (s.empty()) return false;
    for (char c : s) if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}

// ^[%w_%-]+%-([0-9a-f]+)$：贪婪匹配，取最后一个 - 之后、全为小写十六进制的部分
std::optional<std::string> selection_revision(const std::string & sel) {
    for (size_t p = sel.size(); p-- > 0;) {
        if (sel[p] != '-') continue;
        const std::string head = sel.substr(0, p), rev = sel.substr(p + 1);
        if (head.empty() || rev.empty() || !is_w_dash(head)) continue;
        bool hex = true;
        for (char c : rev) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { hex = false; break; }
        if (hex) return rev;
        return std::nullopt;   // 贪婪：最后一个 - 之后不是十六进制，前面的 - 也只会更长
    }
    return std::nullopt;
}

size_t base_overlap(const std::vector<CommitRecord> & base, const std::vector<CommitRecord> & cur) {
    for (size_t len = std::min(base.size(), cur.size()); len >= 1; len--) {
        bool match = true;
        for (size_t j = 0; j < len; j++) {
            const auto & a = base[base.size() - len + j];
            const auto & b = cur[j];
            if (a.text != b.text || a.type != b.type) { match = false; break; }
        }
        if (match) return len;
    }
    return 0;
}

size_t find_overlap(const std::vector<std::string> & prev, const std::vector<std::string> & curr) {
    for (size_t len = std::min(prev.size(), curr.size()) + 1; len-- > 0;) {
        bool match = true;
        for (size_t j = 0; j < len; j++) {
            if (prev[prev.size() - len + j] != curr[j]) { match = false; break; }
        }
        if (match) return len;
    }
    return 0;
}

}  // namespace

void RerankProcessor::reset_globals() {
    shared().carry.clear();
    g_applied_schema.reset();
    g_applied_selection.reset();
    g_applied_selection_set = false;
    g_applied_active.clear();
    g_applied_pleroma.clear();
}

void set_pleroma_check(PleromaCheck check) {
    std::lock_guard<std::recursive_mutex> lk(shared().mu);
    pleroma_check() = std::move(check);
}

void set_pleroma_refine_default(PleromaRefineDefault find) {
    std::lock_guard<std::recursive_mutex> lk(shared().mu);
    pleroma_refine_default() = std::move(find);
}

RerankProcessor::RerankProcessor(SessionHost & host, SessionState & st, AiBackend * ai)
    : host_(host), st_(st), ai_(ai) {}

RerankProcessor::~RerankProcessor() = default;

std::string RerankProcessor::history_text() const {
    std::string s;
    for (const auto & h : st_.history) s += h;
    return s;
}

void RerankProcessor::diag_line(const std::string & msg) {
    const std::string ud = host_.user_dir();
    if (ud.empty()) return;
    const std::string path = ud + "/select_stats_diag.txt";
    long long size = -1;
    if (!append_text(path, date_now("%m-%d %H:%M:%S ") + msg + "\n", &size)) return;
    if (size > 20 * 1024) replace_file(path, path + ".old");
}

void RerankProcessor::reset_history() {
    st_.history.clear();
    st_.prev_hist.clear();
    st_.hist_carried = 0;
    st_.est_deletes = 0;
    st_.hist_trust = CtxTrust::Empty;
    shared().pairs.reset();   // 编辑位置变了，个人词对的「前一个词」也作废
}

namespace {
// 上一次上屏之后最多连续推算这么多次删除。终端等读不到宿主的应用只能靠推算，次数有限，超过就作废
constexpr int kMaxEstDeletes = 16;
}

// 把 Rime 上屏记录里 commit_base 之后的新词接到会话历史末尾（接在退格残留文字之后）。有新词时返回 true
bool RerankProcessor::absorb(const std::vector<CommitRecord> & all, bool bump) {
    if (all.empty()) {
        // Rime 的上屏记录被清空（退格、回车）。残留文字是本会话自己推算的，保留；
        // 还有没对上的上屏词说明发生了没看到的编辑，整份会话历史作废
        if (st_.history.size() > st_.hist_carried) {
            reset_history();
            st_.hist_trust = CtxTrust::Dirty;
            st_.caret_known = false;
        }
        st_.commit_base.clear();
        return false;
    }
    const size_t from = base_overlap(st_.commit_base, all);
    if (all.size() <= from) return false;
    std::vector<std::string> fresh;
    std::vector<std::string> fresh_types;
    for (size_t i = from; i < all.size(); i++) {
        if (!all[i].text.empty()) {
            fresh.push_back(all[i].text);
            fresh_types.push_back(all[i].type);
        }
    }
    if (bump && !host_.get_option("ai_no_log")) {
        const size_t overlap = find_overlap(st_.prev_hist, fresh);
        for (size_t i = overlap; i < fresh.size(); i++) {
            // 造词工坊变体按提交事件类型排除学习计数，不按文本拉黑
            if (fresh_types[i] != "formula" && has_non_ascii(fresh[i])) shared().freq.bump(fresh[i]);
        }
    }
    st_.prev_hist = fresh;
    st_.history.resize(st_.hist_carried);
    st_.history.insert(st_.history.end(), fresh.begin(), fresh.end());
    if (st_.hist_carried > 0) st_.hist_trust = CtxTrust::Estimated;
    else if (!st_.history.empty()) st_.hist_trust = CtxTrust::Valid;
    return true;
}

// 组字之外的编辑。光标已知、选区已收拢（前端在选区非空时报告为 Other）时推算光标前的文字：
// 普通退格删掉会话历史的最后一个字，普通 Delete 删的是光标后的字、光标前不变。其余情况整份会话历史作废
KeyResult RerankProcessor::edit(EditKey kind, const std::vector<CommitRecord> & all, bool prepare) {
    shared().filter_cache.reset();   // 编辑后重打相同词必须重新推理
    st_.formula_ctx.clear();         // 任何编辑均清除下一段公式语义还原
    // 先让宿主快照作废，再推算会话历史、预热：否则预热读到的仍是编辑前的快照
    if (st_.app_ctx && ai_) ai_->edit_reset_context();
    const bool can_estimate = st_.caret_known && st_.est_deletes < kMaxEstDeletes;
    if (can_estimate && kind == EditKey::Delete) return KeyResult::Rejected;
    if (can_estimate && kind == EditKey::Backspace) {
        absorb(all, false);
        if (auto cut = drop_last_char(history_text())) {
            st_.history.clear();
            if (!cut->empty()) st_.history.push_back(*cut);
            st_.hist_carried = st_.history.size();
            st_.prev_hist.clear();
            st_.commit_base = all;   // 已并入残留文字，之后只接新上屏
            st_.hist_trust = st_.history.empty() ? CtxTrust::Empty : CtxTrust::Estimated;
            st_.est_deletes++;
            if (prepare) trigger_prepare();
            return KeyResult::Rejected;
        }
    }
    reset_history();
    st_.hist_trust = CtxTrust::Dirty;
    st_.caret_known = false;
    st_.commit_base = all;           // 旧词永久忽略
    if (prepare) trigger_prepare();
    return KeyResult::Rejected;      // 本键直接还给应用
}

void RerankProcessor::host_edit(EditKey kind, int count) {
    if (kind == EditKey::None || count < 1) return;
    shared().pairs.reset();   // 与编辑键相同：个人词对的「前一个词」作废
    if (!host_.get_option("ai_rerank")) {
        st_.caret_known = false;
        return;
    }
    if (!host_.input().empty()) kind = EditKey::Other;   // 组字时宿主文字被改，无法推算
    if (kind == EditKey::Word) kind = EditKey::Other;   // 删了几个字说不清
    if (kind == EditKey::Other) count = 1;
    const auto all = host_.commit_history();
    for (int i = 1; i <= count; i++) edit(kind, all, i == count);
}

void RerankProcessor::trigger_prepare() {
    if (host_.get_option("ascii_mode")) return;
    const std::string cur = strip_spaces(live_context(host_, st_, ai_));
    if (ai_ && cur != st_.last_prep_ctx) {
        const SeenScope seen(host_, st_, ai_, host_.confirmed_text());
        // prepare 返回 true 才表示预解码真的排上了；模型还没加载好时只触发加载并返回 false
        if (ai_->prepare(cur)) st_.last_prep_ctx = cur;
    }
}

void RerankProcessor::apply_config(const std::optional<std::string> & selection) {
    const std::string ud = host_.user_dir();
    const ConfigReader & sc = host_.config();
    g_applied_schema = host_.schema_id();
    BackendConfig bc;
    if (!ai_->is_daemon() && selection && *selection != "legacy") {
        auto rev = selection_revision(*selection);
        std::string sm, sv;
        if (!ud.empty() && rev && rev->size() == 40) {
            const std::string dir = ud + "/.suzu-models/" + *selection;
            sm = dir + "/suzu.gguf";
            sv = dir + "/suzu.vocab.txt";
        }
        if (!sm.empty() && file_exists(sm) && file_exists(sv)) { bc.model_path = sm; bc.vocab_path = sv; }
        else { bc.model_path = ""; bc.vocab_path = ""; }
    } else if (!ai_->has_set_enabled()) {
        std::string sm = sc.get_string("llm_rerank/student_model").value_or("");
        std::string sv = sc.get_string("llm_rerank/student_vocab").value_or("");
        // 方案没指定模型时，用设置程序里选中的模型；没选过再用用户目录里的 suzu.gguf
        if (sm.empty() && sv.empty() && !ud.empty()) (void)read_active_model(ud, &sm, &sv);
        if (sm.empty() && !ud.empty()) sm = ud + "/suzu.gguf";
        if (sv.empty() && !ud.empty()) sv = ud + "/suzu.vocab.txt";
        if (file_exists(sm) && file_exists(sv)) {
            bc.model_path = sm;
            bc.vocab_path = sv;
        } else {
            std::string mp = sc.get_string("llm_rerank/model_path").value_or("");
            if (mp.empty()) mp = sm;
            if (!mp.empty()) bc.model_path = mp;   // 词表由核心按同名规则找
        }
    }
    if (auto cores = sc.get_int("llm_rerank/cpu_cores")) bc.n_threads = *cores;
    if (!ai_->has_set_enabled()) {
        const int mc = sc.get_int("llm_rerank/max_candidates").value_or(10);
        const int smc = sc.get_int("llm_rerank/sentence_max_candidates").value_or(16);
        bc.min_n_seq_max = std::max(mc, smc) + 1;
    }
    shared().cand_cap.reset();
    const bool gen_on = sc.get_bool("llm_rerank/generate").value_or(true);
    if (gen_on) {
        const int gb = sc.get_int("llm_rerank/gen_beam").value_or(20);
        std::string lex = sc.get_string("llm_rerank/lexicon_dir").value_or("");
        if (!is_w_dash(lex)) lex = "cn_dicts";
        if (ai_->is_daemon()) {
            bc.lexicon = lex;
        } else {
            auto has_lexicon = [](const std::string & dir) {
                return file_exists(dir + "/8105.dict.yaml") || file_exists(dir + "/base.dict.yaml");
            };
            const std::string sd = host_.shared_dir();
            if (!ud.empty() && has_lexicon(ud + "/" + lex)) bc.lexicon = ud + "/" + lex;
            else if (!sd.empty() && has_lexicon(sd + "/" + lex)) bc.lexicon = sd + "/" + lex;
            else if (!ud.empty()) bc.lexicon = ud + "/" + lex;
            if (!ud.empty()) bc.lexicon_user_dir = ud;
            if (!sd.empty() && file_exists(sd + "/en_dicts/en.dict.yaml")) bc.english_dir = sd + "/en_dicts";
        }
        bc.gen_beam = gb;
    }
    const int idle = sc.get_int("llm_rerank/idle_unload_minutes_student").value_or(0);
    bc.idle_unload_sec = std::max(0, idle) * 60;
    if (!ai_->is_daemon()) {
        bc.refiner_path = "";
        RuntimeOverrides::Snapshot snapshot;
        const PleromaCfg pl = read_pleroma(ud, &snapshot);
        const bool loadable = pleroma_loadable(ud, pl, snapshot);   // 文件损坏或写了一半时不加载
        if (loadable && pl.single) {
            bc.model_path = pl.model_a;
            bc.vocab_path = pl.vocab_a;
            bc.model_b_path = "";
            bc.vocab_b_path = "";
            bc.weight_a = 1.0;
        } else if (loadable) {
            bc.model_path = pl.model_a;
            bc.vocab_path = pl.vocab_a;
            bc.model_b_path = pl.model_b;
            bc.vocab_b_path = pl.vocab_b;
            bc.weight_a = pl.weight_a;
            bc.fusion_schedule = pl.schedule;
            bc.refiner_path = pl.refiner;
            bc.refine_weight = pl.refine_weight;
        } else {
            bc.model_b_path = "";   // 不组合：清掉上一次的模型 B
            bc.vocab_b_path = "";
            bc.weight_a = 1.0;
        }
    }
    if (!ai_->is_daemon()) bc.hw_accel = read_hw_accel(host_);
    ai_->apply_config(bc);
}

std::optional<bool> RerankProcessor::daemon_enabled() {
    const std::string js = ai_->status();
    const size_t p = js.find("\"enabled\"");
    if (p == std::string::npos) return std::nullopt;
    size_t i = js.find(':', p);
    if (i == std::string::npos) return std::nullopt;
    i++;
    while (i < js.size() && std::isspace(static_cast<unsigned char>(js[i]))) i++;
    if (js.compare(i, 4, "true") == 0) return true;
    if (js.compare(i, 5, "false") == 0) return false;
    return std::nullopt;
}

bool RerankProcessor::align() {
    auto s = daemon_enabled();
    if (!s) return false;
    if (*s != host_.get_option("ai_rerank")) host_.set_option("ai_rerank", *s);
    return true;
}

void RerankProcessor::wire_session() {
    if (wired_) return;
    wired_ = true;
    if (ai_->has_set_enabled()) {
        settle_until_ = now_sec() + 3;
        align_pending_ = !align();
        align_tries_ = 0;
        align_at_ = 0;
    }
}

void RerankProcessor::load_llm() {
    if (!ai_) return;
    std::optional<std::string> selection;
    std::string active;
    if (!ai_->is_daemon()) {
        const std::string ud = host_.user_dir();
        std::vector<std::string> lines;
        if (!ud.empty() && read_lines(ud + "/.suzu-models/selection", lines)) {
            selection = lines.empty() ? std::string("disabled") : lines[0];
        }
        std::string m, v;
        if (!ud.empty() && read_active_model(ud, &m, &v)) active = m + "|" + v;
    }
    const bool schema_changed = !g_applied_schema || *g_applied_schema != host_.schema_id();
    const bool selection_changed = !g_applied_selection_set || g_applied_selection != selection;
    const bool active_changed = active != g_applied_active;   // 设置程序里切换了模型
    const std::string pleroma = ai_->is_daemon() ? std::string() : read_pleroma(host_.user_dir()).sig;
    const bool pleroma_changed = pleroma != g_applied_pleroma;   // 组合推理换了模型或权重
    const bool hw_accel = !ai_->is_daemon() && read_hw_accel(host_);
    const bool hw_changed = !g_applied_hw_accel || *g_applied_hw_accel != hw_accel;
    if (schema_changed || selection_changed || active_changed || pleroma_changed || hw_changed) {
        try {
            apply_config(selection);
            g_applied_selection = selection;
            g_applied_selection_set = true;
            g_applied_active = active;
            g_applied_pleroma = pleroma;
            g_applied_hw_accel = hw_accel;
        } catch (const std::exception & e) {
            g_applied_schema.reset();
            diag_line(std::string("apply_config error: ") + e.what());
        }
    }
    wire_session();
}

void RerankProcessor::init() {
    load_llm();
    shared().pairs.init(host_.user_dir() + (host_.is_weasel() ? "\\" : "/") + "recent_pairs.tsv");
    // 选词统计
    const std::string ud = host_.user_dir();
    if (!ud.empty()) {
        stats_on_ = file_exists(ud + "/select_stats.enabled");
        corpus_on_ = file_exists(ud + "/select_corpus.enabled");
        shared().select_stats_on = stats_on_ || corpus_on_;   // 与 Lua 一致：以最近初始化的会话为准
        if (stats_on_ || corpus_on_) {
            spath_ = ud + "/select_stats.tsv";
            cpath_ = ud + "/select_corpus.tsv";
            rpath_ = ud + "/select_replay.jsonl";
            anchor_rate_ = host_.config().get_double("llm_rerank/select_anchor_rate").value_or(0.1);
            prev_commit_t_ = now_sec();
            diag_line(std::string("init stats_on=") + (stats_on_ ? "true" : "false") +
                      " corpus_on=" + (corpus_on_ ? "true" : "false"));
        }
        int days = host_.config().get_int("llm_rerank/input_log_days").value_or(30);
        input_log_ = InputLog::attach(ud, days, host_.commit_history(), host_.get_option("ai_no_log"));
        if (input_log_) shared().select_stats_on = true;
    }
}

void RerankProcessor::fini() { input_log_.reset(); }

std::string RerankProcessor::model_kind() {
    const int64_t now = now_sec();
    if (now - model_ts_ > 60) {
        model_ts_ = now;
        if (ai_) model_cache_ = ai_->status().find("\"student\":true") != std::string::npos ? "s" : "-";
    }
    return model_cache_;
}

void RerankProcessor::on_option(const std::string & name) {
    // 接线顺序与 Lua 版一致：熄屏、AI 开关（Android），清上文，光标换词查询
    if (ai_ && ai_->has_screen_off() && name == "screen_off") ai_->screen_off(host_.get_option("screen_off"));
    if (ai_ && ai_->has_set_enabled() && name == "ai_rerank") {
        const bool v = host_.get_option("ai_rerank");
        const bool manual = host_.get_option("_ai_manual");
        if (manual) host_.set_option("_ai_manual", false);
        bool done = false;
        if (!manual && now_sec() <= settle_until_) {
            if (auto s = daemon_enabled()) {
                if (*s != v) host_.set_option("ai_rerank", *s);
                done = true;
            }
        }
        if (!done) ai_->set_enabled(v);
    }
    if (name == "ai_rerank" && !host_.get_option(name)) {
        shared().carry.clear();
        if (ai_) ai_->forget_memo();
    }
    if (name == "ai_no_log" && host_.get_option(name)) {
        // 进入受限输入框时切断学习，不与上一个输入框连起来
        st_.formula_ctx.clear();
        shared().pairs.reset();
        learned_ = {};
    }
    if (name == "ai_ctx_reset" && host_.get_option(name)) {
        host_.set_option(name, false);
        if (input_log_) input_log_->note_reset(host_.get_option("ai_no_log"), st_);   // 清空前记，带上清掉了什么
        st_.formula_ctx.clear();
        reset_history();
        st_.hist_trust = CtxTrust::Dirty;
        st_.caret_known = false;
        st_.commit_base = host_.commit_history();
        shared().filter_cache.reset();
    }
    if (name == "suzu_fix_lookup" && ai_ && ai_->has_lookup()) fix_lookup_option();
}

void RerankProcessor::on_select(const SelectQuery & q) {
    if (q.cand && q.cand->type == "formula") {
        // 造词工坊条目：跳过纠错偏好、选词统计、训练标注和误纠错反馈，保留正常清理钩子
        return;
    }
    choice_memory(q);
    if (stats_on_ || corpus_on_) select_stats(q);
    if (ai_ && ai_->has_fix_note()) fix_note(q);
    if (input_log_) {
        auto s = resolve_selection(q, st_.select_info, "log");
        input_log_->on_select(host_.commit_history(), s, host_.get_option("ai_rerank"), host_.get_option("ai_no_log"));
    }
}

void RerankProcessor::on_commit() {
    // 上屏后光标在刚上屏的文字之后，选区已收拢
    st_.caret_known = true;
    st_.est_deletes = 0;
    if (stats_on_ || corpus_on_) prev_commit_t_ = now_sec();
    const auto & h = host_.commit_history();
    if (input_log_) input_log_->on_commit(h, host_.get_option("ai_no_log"));
}

int64_t RerankProcessor::undo_seconds() const {
    const int v = host_.config().get_int("recent_boost_filter/undo_seconds").value_or(10);
    return std::max(0, std::min(10, v));
}

RerankProcessor::Learned RerankProcessor::take_learned() { return std::exchange(learned_, {}); }

void RerankProcessor::revise(const Learned & l) {
    shared().pairs.revert(l.selection);
    if (corpus_on_ && !l.corpus_id.empty()) append_text(cpath_, "revise\t" + l.corpus_id + "\n");
}

void RerankProcessor::choice_memory(const SelectQuery & q) {
    if (host_.get_option("ai_no_log") || host_.get_option("suzu_corr_off")) return;
    auto s = resolve_selection(q, st_.select_info, "choice");
    if (!s || !s->whole || !is_lower_alpha(s->input)) return;
    // 整段上屏时上屏已先发生，要用过滤器在上屏前记下的“前一个词”
    std::optional<std::string> prev = s->filled ? s->info->prev : shared().pairs.prev();
    learned_.selection = shared().pairs.record_selection(prev, s->input, s->text, s->sel > 1 ? 2.0 : 0.5, s->info ? s->info->raw_top : "");
}

void RerankProcessor::select_stats(const SelectQuery & q) {
    fired_++;
    if (fired_ <= 3) diag_line("select_notifier fired #" + std::to_string(fired_));
    try {
        if (host_.get_option("ai_no_log")) return;
        auto s = resolve_selection(q, st_.select_info, "stats");
        if (!s) return;
        const std::string & text = s->text;
        const std::string & input = s->input;
        const int64_t now = now_sec();
        const std::string key = input + "\x01" + text;
        if (key == last_key_ && now - last_t_ <= 1) return;
        last_key_ = key;
        last_t_ = now;
        const int sel = s->sel;
        const int ai = host_.get_option("ai_rerank") ? 1 : 0;
        const auto & info = s->info;
        const bool fresh = info != nullptr;
        int o = sel, f = sel, n = 0, gated = 0, mtop = 0;
        std::string s1 = "-", mg10 = "-", iv = "-", cb = "-";
        if (ai == 1 && fresh) {
            auto oi = info->o.find(text);
            o = oi != info->o.end() ? oi->second : 0;
            auto fi = info->f.find(text);
            f = fi != info->f.end() ? fi->second : sel;
            n = info->n;
            s1 = info->s1;
            if (info->mg) {
                const double v = std::max(-99.0, std::min(99.0, std::floor(*info->mg * 10 + 0.5)));
                mg10 = std::to_string(static_cast<long long>(v));
            }
            gated = info->gated;
            mtop = info->mtop;
            if (!info->bt.empty()) {
                iv = info->ft != info->bt ? "1" : "0";   // AI 改了首位
                cb = text == info->bt ? "1" : "0";        // 选中的是不用模型时的首位
            }
        }
        const std::string ctx_all = history_text();
        const int clen = std::max(0, utf8_len(ctx_all));
        const int bucket = clen == 0 ? 0 : clen <= 2 ? 1 : clen <= 9 ? 2 : 3;
        auto append = [&](const std::string & path, const std::string & line, long long limit) {
            long long size = -1;
            if (!append_text(path, line, &size)) return;
            if (size > limit) {
                if (path == cpath_ || path == rpath_) archive_rotate(path);
                else replace_file(path, path + ".old");
            }
        };
        if (stats_on_) {
            std::string sid = host_.schema_id();
            if (sid.empty()) sid = "-";
            std::string pack = host_.config().get_string("llm_rerank/lexicon_dir").value_or("");
            if (pack.empty()) pack = "-";
            const int tl = utf8_len(text);
            char b[512];
            std::snprintf(b, sizeof b, "%lld\t%d\t%s\t%zu\t%d\t%d\t%d\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%s\t%s\n",
                          static_cast<long long>(now), ai, model_kind().c_str(), input.size(), n, o, f, bucket,
                          tl < 0 ? 0 : tl, s->type.c_str(), s1.c_str(), mg10.c_str(), gated, mtop, sid.c_str(),
                          pack.c_str(), iv.c_str(), cb.c_str());
            append(spath_, b, 2 * 1024 * 1024);
        }
        const int tl = utf8_len(text);
        if (corpus_on_ && has_cjk3(text) && (tl < 0 ? 99 : tl) <= 12) {
            const char * kind = nullptr;
            if (sel > 1) kind = "hard";
            else if (random_unit() < anchor_rate_) kind = "anchor";
            if (kind) {
                seq_++;
                const std::string id = std::to_string(now) + "-" + std::to_string(seq_);
                const std::string ft = fresh ? info->ft : text;
                const std::string of = fresh ? info->of : text;
                const long long dt = std::min<long long>(now - prev_commit_t_, 9999);
                char rate[32];
                std::snprintf(rate, sizeof rate, "%g", anchor_rate_);
                const std::string line = id + "\t" + std::to_string(now - now % 60) + "\t" +
                                         std::to_string(input.size()) + "\t" + utf8_last(ctx_all, 6) + "\t" + text +
                                         "\t" + ft + "\t" + of + "\t" + kind + "\t" + std::to_string(dt) + "\t" +
                                         model_kind() + "\t" + rate + "\n";
                append(cpath_, line, 2 * 1024 * 1024);
                learned_.corpus_id = id;
                if (fresh && info->rp && info->has_nat) {
                    JValue j = JValue::object();
                    j.set("v", JValue::integer(1));
                    j.set("id", JValue::str(id));
                    j.set("ts", JValue::integer(now - now % 60));
                    j.set("kind", JValue::str(kind));
                    j.set("model", JValue::str(model_kind()));
                    j.set("ar", JValue::number(anchor_rate_));
                    j.set("input", JValue::str(input));
                    j.set("sel", JValue::integer(sel));
                    j.set("chosen", JValue::str(text));
                    j.set("ft", JValue::str(info->ft));
                    j.set("of", JValue::str(info->of));
                    j.set("s1", JValue::str(info->s1));
                    j.set("gated", JValue::integer(info->gated));
                    j.set("post_head", JValue::integer(static_cast<int>(info->post_head)));
                    j.set("dt", JValue::integer(dt));
                    j.set("rp", *info->rp);
                    append(rpath_, j.encode() + "\n", 2 * 1024 * 1024);
                }
            }
        }
    } catch (const std::exception & e) {
        diag_line(std::string("callback error: ") + e.what());
    }
}

void RerankProcessor::fix_note(const SelectQuery & q) {
    auto s = resolve_selection(q, st_.select_info, "fix");
    const auto info = s ? s->info : nullptr;
    if (!(s && s->whole && info && info->rp && info->has_nat && host_.get_option("ai_rerank") &&
          !host_.get_option("ai_no_log"))) {
        ai_->fix_note(nullptr, {}, false);
        return;
    }
    std::optional<int> e;
    for (const auto & x : info->nat) if (x.t == s->text) { e = x.e; break; }
    std::vector<std::string> cands;
    std::unordered_set<std::string> seen{s->text};
    for (const auto & x : info->nat) {
        if (cands.size() >= 8) break;
        if (e && x.e == *e && !seen.count(x.t) && has_cjk3(x.t)) {
            seen.insert(x.t);
            cands.push_back(x.t);
        }
    }
    const bool aichg = s->sel == 1 && info->ft != info->of && s->text == info->ft;
    if (!cands.empty()) ai_->fix_note(&s->text, cands, aichg);
    else ai_->fix_note(nullptr, {}, false);
}

void RerankProcessor::fix_lookup_option() {
    auto task = ai_->lookup_take();
    if (!task) return;
    if (host_.get_option("ai_no_log")) { ai_->lookup_put(task->id, std::nullopt, std::nullopt, {}); return; }
    const std::string dict = host_.config().get_string("translator/dictionary").value_or("suzu");
    std::vector<std::string> chars = utf8_chars(task->text);
    int queries = 0;
    constexpr int kMaxQueries = 40;
    auto readings = [&](const std::string & ch) -> std::optional<std::vector<std::string>> {
        if (!(ch.size() == 3 && has_cjk3(ch))) return std::nullopt;
        auto v = host_.reverse_lookup(dict, ch);
        if (!v || v->empty()) return std::nullopt;
        std::vector<std::string> list;
        std::string cur;
        std::string low = *v;
        for (auto & c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        low += ' ';
        for (char c : low) {
            if (c >= 'a' && c <= 'z') { cur += c; continue; }
            if (!cur.empty()) {
                if (std::find(list.begin(), list.end(), cur) == list.end()) list.push_back(cur);
                cur.clear();
                if (list.size() >= 3) break;
            }
        }
        if (list.empty()) return std::nullopt;
        return list;
    };
    auto query = [&](const std::string & input, int n) {
        queries++;
        std::vector<std::string> out;
        bool ok = false;
        auto res = host_.query(input, QuerySegment::Abc, 80, ok);
        for (const auto & c : res) if (c.end == input.size() && utf8_len(c.text) == n) out.push_back(c.text);
        return out;
    };
    auto try_span = [&](int s, int e) -> std::optional<std::vector<std::string>> {
        if (s < 0 || e > static_cast<int>(chars.size()) || e <= s) return std::nullopt;
        std::vector<std::vector<std::string>> rds;
        for (int i = s; i < e; i++) {
            auto r = readings(chars[i]);
            if (!r) return std::nullopt;
            rds.push_back(*r);
        }
        std::string word;
        for (int i = s; i < e; i++) word += chars[i];
        std::vector<std::string> pick(rds.size());
        std::function<std::optional<std::vector<std::string>>(size_t)> walk =
            [&](size_t i) -> std::optional<std::vector<std::string>> {
            if (queries >= kMaxQueries) return std::nullopt;
            if (i >= rds.size()) {
                std::string in;
                for (auto & p : pick) in += p;
                auto res = query(in, static_cast<int>(rds.size()));
                if (std::find(res.begin(), res.end(), word) == res.end()) return std::nullopt;
                std::vector<std::string> list{word};
                for (auto & w : res) {
                    if (std::find(list.begin(), list.end(), w) == list.end()) list.push_back(w);
                    if (list.size() >= 9) break;
                }
                if (list.size() > 1) return list;
                return std::nullopt;
            }
            for (auto & r : rds[i]) {
                pick[i] = r;
                if (auto got = walk(i + 1)) return got;
            }
            return std::nullopt;
        };
        return walk(0);
    };
    const int cur = task->cur;
    const int spans[][3] = {{cur, cur + 1, 6}, {cur, cur + 2, 6}, {cur - 1, cur + 1, 6}, {cur, cur + 3, 3},
                            {cur - 1, cur + 2, 3}, {cur - 2, cur + 1, 3}, {cur, cur + 4, 3}};
    std::optional<int> fs, fe;
    std::vector<std::string> out;
    bool have = false;
    for (const auto & sp : spans) {
        if (auto list = try_span(sp[0], sp[1])) {
            const size_t n = std::min(list->size(), static_cast<size_t>(sp[2] + 1));
            if (!have) {
                have = true;
                fs = sp[0];
                fe = sp[1];
                for (size_t i = 0; i < n; i++) out.push_back((*list)[i]);
            } else {
                for (size_t i = 1; i < n; i++)
                    out.push_back("\x01" + std::to_string(sp[0]) + ":" + std::to_string(sp[1]) + ":" + (*list)[i]);
            }
        }
        if (queries >= kMaxQueries) break;
    }
    if (have) ai_->lookup_put(task->id, fs, fe, out);
    else ai_->lookup_put(task->id, std::nullopt, std::nullopt, {});
}

KeyResult RerankProcessor::process_key(const KeyInfo & key) {
    if (align_pending_) {
        const int64_t now = now_sec();
        if (now != align_at_) {
            align_at_ = now;
            align_tries_++;
            if (align() || align_tries_ >= 5) align_pending_ = false;
        }
    }
    if (key.release) return KeyResult::Noop;
    if (input_log_)
        input_log_->on_key(host_.commit_history(), host_.input(), key.repr, host_.get_option("ascii_mode"),
                           host_.get_option("ai_no_log"));

    if (!wired_ || !g_applied_schema || *g_applied_schema != host_.schema_id()) load_llm();
    else if (ai_ && !ai_->is_daemon() && read_pleroma(host_.user_dir()).sig != g_applied_pleroma) load_llm();   // 组合设置热更新

    // 与 AI 开关无关：编辑键让个人词对的“前一个词”作废。学过的要不要撤回由会话的总账决定
    if (host_.input().empty() && processor_edit_key(key.repr)) {
        shared().pairs.reset();
        // AI 关闭时不维护会话历史，光标位置也就不再算已知
        if (!host_.get_option("ai_rerank")) st_.caret_known = false;
    }

    if (!host_.get_option("ai_rerank")) return KeyResult::Noop;
    if (ai_) ai_->touch();
    if (host_.input().empty()) st_.rerank.reset();
    if (ai_ && !ai_->is_ready()) st_.last_prep_ctx.clear();

    const auto all = host_.commit_history();
    // 编辑键：作废、推算之后至多预热一次（在 edit 里），不先拿编辑前的上文预热
    if (host_.input().empty() && processor_edit_key(key.repr)) return edit(edit_key_kind(key.repr), all);
    trigger_prepare();
    if (absorb(all, true)) trigger_prepare();
    return KeyResult::Noop;
}

// ---------------------------------------------------------------- 上文接入层

namespace {
constexpr int64_t kPrepTtl = 30;   // 超过 30 秒允许同上文再次预解码
}

AppContext::AppContext(SessionHost & host, SessionState & st, AiBackend * ai) : host_(host), st_(st), ai_(ai) {}

void AppContext::init() {
    st_.app_ctx = true;
    st_.history_mode = host_.config().get_string("llm_rerank/context_source").value_or("") == "history";
    st_.carry_on = host_.config().get_int("llm_rerank/context_carry").value_or(1) != 0;
}

std::optional<std::string> AppContext::app_context_text(const std::string & extra) {
    if (st_.history_mode || !ai_ || !ai_->has_host_context()) return std::nullopt;
    auto t = ai_->llm_context();
    if (t && t->size() + extra.size() > 0) {
        std::string merged = strip_spaces(append_commit_once(*t, extra));
        std::string c = clean_context(st_.formula_ctx.map(host_, merged));
        if (han_count(c) >= 2) return c;
    }
    return std::nullopt;
}

void AppContext::prepare_text(const std::string & c0, const std::string & extra) {
    const std::string c = strip_spaces(c0);
    const int64_t now = now_sec();
    if (ai_ && (!st_.app_last_prep || c != *st_.app_last_prep || now - st_.app_last_prep_t >= kPrepTtl)) {
        const SeenScope seen(host_, st_, ai_, extra);
        if (ai_->prepare(c)) {
            st_.app_last_prep = c;
            st_.app_last_prep_t = now;
        }
    }
}

void AppContext::on_option(const std::string & name) {
    if (name == "ai_ctx_reset" && host_.get_option(name)) {
        st_.app_last_prep.reset();
        st_.app_last_prep_t = 0;
        return;
    }
    if (name != "ai_ctx_prepare" || !host_.get_option(name)) return;
    host_.set_option(name, false);
    if (!host_.input().empty() || host_.get_option("ascii_mode") || !host_.get_option("ai_rerank")) return;
    if (app_context_text()) prepare_text(session_context(host_, st_, ai_));
}

void AppContext::on_edit() {
    st_.formula_ctx.clear();
    if (ai_ && host_.get_option("ai_rerank")) ai_->edit_reset_context();
}

void AppContext::on_commit() {
    if (!ai_ || !host_.get_option("ai_rerank")) return;
    // 上屏这一刻就预解码下一段上文（光标前文 + 刚上屏的字）；要在 kick 之前取快照
    if (!host_.get_option("ascii_mode")) {
        auto txt = host_.commit_text();
        if (txt && !txt->empty()) {
            if (st_.carry_on && !host_.get_option("ai_no_log"))
                shared().carry.note(strip_spaces(visible_context(host_, st_, ai_, *txt)), now_sec());
            prepare_text(session_context(host_, st_, ai_, *txt), *txt);
        }
    }
    ai_->kick_context();
}

KeyResult AppContext::process_key(const KeyInfo & key) {
    if (key.release) return KeyResult::Noop;
    if (!ai_ || !host_.get_option("ai_rerank")) return KeyResult::Noop;
    // 点击：光标可能移动，上屏历史不再代表光标前的内容
    if (ai_->click_happened()) {
        st_.formula_ctx.clear();
        host_.set_option("ai_ctx_reset", true);
        ai_->edit_reset_context();
    }
    // 切换到别的应用：旧窗口的历史不能冒充新窗口的上文
    if (ai_->fg_changed()) {
        st_.formula_ctx.clear();
        host_.set_option("ai_ctx_reset", true);
    }
    if (host_.input().empty() && app_ctx_edit_key(key.repr)) {
        st_.formula_ctx.clear();
        ai_->edit_reset_context();
    }
    // 英文模式下直接打进应用的字符不经过上屏：只作废快照，不重读，也不预解码
    if (host_.get_option("ascii_mode")) {
        if (host_.input().empty() && !key.ctrl && !key.alt && key.keycode >= 0x20 && key.keycode < 0x7f) {
            st_.formula_ctx.clear();
            ai_->invalidate_context();
        }
        return KeyResult::Noop;
    }
    prepare_text(live_context(host_, st_, ai_), host_.confirmed_text());
    if (!ai_->is_ready()) st_.app_last_prep.reset();
    return KeyResult::Noop;
}

}  // namespace suzu::logic
