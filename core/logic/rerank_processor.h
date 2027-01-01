// AI 重排的按键处理器（原 ai_rerank_processor.lua）与宿主上文接入层（原 ai_rerank_app_ctx.lua）。
// 每个 Rime 会话各一个实例，与同一会话的过滤器共用 SessionState。通知（选项、选词、上屏）由适配层按 Lua 时期的接线顺序转来。
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/context_text.h"
#include "logic/host.h"
#include "logic/input_log.h"
#include "logic/shared.h"

namespace suzu::logic {

struct KeyInfo {
    std::string repr;      // KeyEvent::repr()
    bool release = false;
    bool ctrl = false, alt = false;
    int keycode = 0;
};

enum class KeyResult { Rejected = 0, Accepted = 1, Noop = 2 };

// 组合推理（Pleroma）加载前的文件检查使用即将加载的设置快照。
// 输入法进程里由 input-core 装上 pleroma::load_ready（与设置页、Android 加载计划同一规则：大小与词表校验值）；
// 没装时（例如单测）只看文件在不在
using PleromaCheck = std::function<bool(const std::string & user_dir, const RuntimeOverrides::Snapshot & snapshot)>;
void set_pleroma_check(PleromaCheck check);

// 选择里没写精排占比时（旧版本保存的），按两个模型的 id 查预设里的占比；没有时为空，由核心用默认值。
// 每次按键都会问，由装的一方记住结果
using PleromaRefineDefault = std::function<std::optional<double>(const std::string & id_a, const std::string & id_b)>;
void set_pleroma_refine_default(PleromaRefineDefault find);

class RerankProcessor {
public:
    RerankProcessor(SessionHost & host, SessionState & st, AiBackend * ai);
    ~RerankProcessor();

    void init();
    void fini();
    KeyResult process_key(const KeyInfo & key);
    void on_option(const std::string & name);
    void on_select(const SelectQuery & q);
    void on_commit();
    // 前端报告组字之外的编辑（按键没有经过处理器时，例如 Windows 空闲时直接交给应用的退格）
    // 宿主里发生了 count 次同类编辑（连按退格合成一条），推算完只预热一次
    void host_edit(EditKey kind, int count = 1);
    // 刚才的 on_select 记下了什么（取一次即清空），撤回时交回 revise。撤不撤由会话的总账决定
    struct Learned { PersonalPairs::Selection selection; std::string corpus_id; };
    Learned take_learned();
    void revise(const Learned & l);              // 退回选择与让位，训练语料里标上“被修改”
    // 撤回时限（秒）：recent_boost_filter/undo_seconds，默认 10，0 为关闭。每次读配置，设置改完即生效
    int64_t undo_seconds() const;

    // 测试用：模型配置是否按当前方案下发过
    static void reset_globals();

private:
    void load_llm();
    void apply_config(const std::optional<std::string> & selection);
    void wire_session();
    void trigger_prepare();
    void reset_history();
    KeyResult edit(EditKey kind, const std::vector<CommitRecord> & all, bool prepare = true);
    bool absorb(const std::vector<CommitRecord> & all, bool bump);
    void diag_line(const std::string & msg);
    void select_stats(const SelectQuery & q);
    void choice_memory(const SelectQuery & q);
    void fix_note(const SelectQuery & q);
    void fix_lookup_option();
    std::string model_kind();
    std::string history_text() const;

    SessionHost & host_;
    SessionState & st_;
    AiBackend * ai_;
    bool wired_ = false;
    std::unique_ptr<InputLog> input_log_;
    // 选词统计与训练语料
    bool stats_on_ = false, corpus_on_ = false;
    std::string spath_, cpath_, rpath_;
    double anchor_rate_ = 0.1;
    std::string model_cache_ = "-";
    int64_t model_ts_ = 0;
    std::string last_key_;
    int64_t last_t_ = 0, prev_commit_t_ = 0;
    int seq_ = 0;
    Learned learned_;
    int fired_ = 0;
    // Android：开关对齐
    bool align_pending_ = false;
    int align_tries_ = 0;
    int64_t align_at_ = 0, settle_until_ = 0;
    bool align();
    std::optional<bool> daemon_enabled();
};

class AppContext {
public:
    AppContext(SessionHost & host, SessionState & st, AiBackend * ai);
    void init();
    KeyResult process_key(const KeyInfo & key);
    void on_option(const std::string & name);
    void on_commit();
    // 组字之外的编辑（退格、点击等）：宿主快照立刻作废，等前端推新快照
    void on_edit();

private:
    void prepare_text(const std::string & c, const std::string & extra = "");   // extra：可见文字之后还没进应用的字
    std::optional<std::string> app_context_text(const std::string & extra = "");
    SessionHost & host_;
    SessionState & st_;
    AiBackend * ai_;
};

}  // namespace suzu::logic
