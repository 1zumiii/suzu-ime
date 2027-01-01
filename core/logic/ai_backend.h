// 推理后端接口：对应原 Lua 模块 rime_llm 的函数。业务层只通过它访问模型与宿主上文。
// 桌面端的实现直接调进程内引擎（core/logic_engine），Android 端走守护进程客户端，测试用假实现。
#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace suzu::logic {

struct ScoreOutcome {
    bool ok = false;
    std::string why;                                  // 失败原因：unprepared、timeout、no_model……
    std::vector<std::string> rank;                    // 按分数降序（同分保持原顺序），含无效分的候选
    std::unordered_map<std::string, double> scores;   // 本次打分的分数（get_scores 的结果）
};

// 非阻塞异步打分结果（造词工坊多解组内消歧用：首屏 0 等待）
struct AsyncScoreOutcome {
    enum class State { Ready, Pending, Unavailable };
    State state = State::Unavailable;
    std::string why;                                  // Ready 为空；Pending 为 queued/inflight；Unavailable 为具体原因
    std::vector<std::string> rank;                    // Ready 时按分数降序
    std::unordered_map<std::string, double> scores;   // Ready 时各候选分数
};

struct GenWord {
    std::string w;
    double s = 0;   // 模型分
    int r = 0;      // 词频名次
};

struct GenOutcome {
    bool ok = false;
    std::string why;
    std::vector<GenWord> words;
};

struct ScoreGenOutcome {
    ScoreOutcome score;              // score.ok 为假且 score.why 为 not_tried 时表示没试
    bool gen_ok = false;
    std::string gen_why;             // 生成没成功的原因；not_tried 表示没试
    std::vector<GenWord> gen;
};

struct PathScore {
    std::string w;
    double s = 0;
};

struct MixedOptions {
    std::optional<double> dict_letter, unk_letter, edge, cap_pinyin, case_variant, lower_extra;
    std::optional<int> ctx_mode;
    bool lower = false;
    bool lower_ambiguous = false;   // 高歧义英文识别：能整串切成全拼的小写输入也找英文（见 Lexicon 的 MixedOptions）
};

struct MixedOutcome {
    bool ok = false;
    std::string why;
    std::vector<PathScore> paths;
    std::optional<double> plain;
    bool latin_scored = false;   // 首选里的英文按中文替身打过分，可与纯中文的分数直接比
};

// 键盘误触纠错（单处邻键替换）：最好的纠错整句，它的纠错代价与相对精确首选的模型分差
struct TypoOutcome {
    bool ok = false;
    std::string why;
    std::string text;              // 空 = 没有纠错候选
    double cost = 0;
    std::optional<double> margin;  // 精确词图为空时没有
    std::optional<double> head_margin;   // 纠错整句减去调用方给的首位（同一上下文、同一口径）；没给首位或首位打不了分时没有
};

// 下发给核心的配置（原 ai_rerank_processor.apply_config 写的属性）
struct BackendConfig {
    std::optional<std::string> model_path, vocab_path;   // set_model；两者都空表示清除
    std::optional<int> n_threads;
    std::optional<int> min_n_seq_max;                    // 只调大不调小
    std::optional<std::string> lexicon;                  // 词库目录名（守护进程用 set_lexicon）或完整路径（进程内）
    std::optional<std::string> lexicon_user_dir;         // 进程内：用户目录（附加词库、用户导入词库），与内置词库目录分开传
    std::optional<std::string> english_dir;              // 进程内：英文词典目录；不给时取词库目录旁边的 en_dicts
    std::optional<int> gen_beam;
    int idle_unload_sec = 0;
    // 组合推理（Pleroma）：第二个模型与权重。model_b_path 为空串表示不组合；与 model_path 一起下发
    std::optional<std::string> model_b_path, vocab_b_path;
    std::optional<double> weight_a;          // 模型 A（model_path）的权重，0~1
    std::optional<int> fusion_schedule;
    std::optional<std::string> refiner_path;  // 组合之上的精排模型（带记忆），空串表示不用；只有进程内后端用
    std::optional<double> refine_weight;     // 精排占多少（0~1），与 refiner_path 一起下发；空 = 核心的默认值
    std::optional<bool> hw_accel;            // 硬件加速（ime-188）；只有进程内后端用
};

class AiBackend {
public:
    virtual ~AiBackend() = default;

    // 能力：没有的函数在 Lua 里是 nil，这里用 has_* 表示
    virtual bool has_generate() const { return false; }
    virtual bool has_score_gen() const { return false; }
    virtual bool has_lattice() const { return false; }
    virtual bool has_mixed() const { return false; }
    virtual unsigned typo_generation() const { return 0; }  // 服务换代后不能复用旧模型的判定
    virtual bool has_typo() const { return false; }
    virtual bool has_word_freq() const { return false; }
    virtual bool is_daemon() const { return false; }      // Android 守护进程（Lua 里以 set_lexicon/set_enabled 是否存在来区分）
    virtual bool has_fix_note() const { return false; }
    virtual bool has_lookup() const { return false; }
    virtual bool has_host_context() const { return false; }
    virtual int context_chars() const { return 0; }   // 模型实际用的上文窗口（字），0 为不知道

    virtual ScoreOutcome score(const std::string & ctx, const std::vector<std::string> & cands, bool allow_sync) = 0;
    // 非阻塞查询或投递独立批量打分：命中缓存立刻返回 Ready，未命中则后台排队并立刻返回 Pending（不阻塞调用线程）；
    // 关闭、未就绪、无上文或后端不支持时返回 Unavailable。
    virtual AsyncScoreOutcome score_async(const std::string & ctx, const std::vector<std::string> & cands,
                                          const std::string & /*scope*/, bool /*submit*/) {
        (void)ctx;
        (void)cands;
        return {AsyncScoreOutcome::State::Unavailable, "unsupported", {}, {}};
    }
    virtual GenOutcome generate(const std::string &, const std::string &, int, bool) { return {false, "unsupported", {}}; }
    virtual ScoreGenOutcome score_gen(const std::string &, const std::vector<std::string> &, const std::string &, int,
                                      bool /*gen_first*/) {
        ScoreGenOutcome o;
        o.score.why = "not_tried";
        o.gen_why = "not_tried";
        return o;
    }
    virtual std::optional<std::vector<PathScore>> lattice(const std::string &, const std::string &, int, int, double, int,
                                                          bool /*async_refresh*/ = false) {
        return std::nullopt;
    }
    virtual MixedOutcome mixed(const std::string &, const std::string &, int, int, double, const MixedOptions &,
                               bool /*async_refresh*/ = false) {
        return {};
    }
    // ctx, input, beam, beam_corr, max_homophones, budget_ms, keep_typo, head（当前首位的文字，可空）
    virtual TypoOutcome typo(const std::string &, const std::string &, int, int, int, double, int,
                             const std::string &) {
        return {};
    }
    virtual std::optional<int> word_freq(const std::string &) { return std::nullopt; }

    // 英文词的中文意思，各带一个常用程度：英文与这个意思在中文文字里的频率之比（自然对数，不大于 0 的居多）
    virtual std::vector<std::pair<std::string, double>> meanings(const std::string &) { return {}; }

    // 带记忆的精排（见 runtime/refine_stage.h）。set_seen：之后的 prepare 与打分用这段可见文字更新记忆，空串表示不用
    virtual bool has_memo() const { return false; }
    virtual void set_seen(const std::string & /*text*/, int64_t /*now_sec*/) {}
    virtual void forget_memo() {}

    virtual bool prepare(const std::string & ctx) = 0;
    virtual bool is_ready() = 0;
    virtual void touch() {}
    virtual std::string status() { return "{}"; }
    // 编码匹配（ECMAScript 正则全串匹配，空模式恒真，非法模式回退默认）
    virtual bool match_code(const std::string & pattern, const std::string & code);

    // 时限（毫秒）与超时计数
    virtual double budget_ms() const { return 40; }
    virtual void set_budget_ms(double) {}
    virtual long long timeouts() const { return 0; }

    virtual void apply_config(const BackendConfig &) {}
    virtual int n_seq_max() const { return 11; }

    // 宿主上文（光标前文字）
    virtual std::optional<std::string> llm_context() { return std::nullopt; }
    virtual void kick_context() {}
    virtual void edit_reset_context() {}
    virtual void invalidate_context() {}
    virtual bool fg_changed() { return false; }
    virtual bool click_happened() { return false; }

    // Android：守护进程开关、熄屏、选错修正登记、光标换词查询
    virtual bool has_set_enabled() const { return false; }
    virtual void set_enabled(bool) {}
    virtual bool has_screen_off() const { return false; }
    virtual void screen_off(bool) {}
    virtual void fix_note(const std::string * /*text*/, const std::vector<std::string> &, bool) {}
    struct LookupTask { long long id = 0; std::string text; int cur = 0; };
    virtual std::optional<LookupTask> lookup_take() { return std::nullopt; }
    virtual void lookup_put(long long, std::optional<int>, std::optional<int>, const std::vector<std::string> &) {}
};

}  // namespace suzu::logic
