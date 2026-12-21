// 直接用 librime 的 C++ 接口（macOS 发布包导出全部 C++ 符号；Android 静态链接源码）。
// 本头文件不出现 Rime 的类型，也不包含 rime_api.h：rime_api.h 把 Bool/True/False 定义成宏，
// 会与 core/logic/json.h 冲突，所以只有 rime_cxx.cpp 与 rime_ledger.cpp 包含 Rime 头文件。
// 调用方必须持有 rime_mu（与 C API 一样串行访问会话）。
#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "logic/host.h"
#include "logic/select_info.h"
#include "pipeline/runner.h"

namespace suzu::input::native {

using RimeSid = uintptr_t;

// 会话适配：选项、配置、上屏记录、反查库与 script_translator 查询。会话不存在时各方法返回空值
std::unique_ptr<logic::SessionHost> make_host(RimeSid sid);

// 当前段落菜单的惰性读取：Rime 的 Menu 本来就是按需拉取翻译结果的，这里逐个读，不多拉。
// Item::cand.src 是候选在菜单里的绝对下标，选词时原样交给 select_candidate。
class MenuCursor : public pipeline::Source {
public:
    MenuCursor();
    ~MenuCursor() override;
    // 绑定当前段落；没有组合或菜单时返回 false
    bool open(RimeSid sid);
    bool next(pipeline::Item & out) override;
    size_t segment_start() const;
    size_t segment_end() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 选词通知里能取到的信息（与 suzu_core.lua 的 select_query 相同）
logic::SelectQuery select_query(RimeSid sid);

// Rime 上下文的通知；返回的句柄析构时断开连接
struct Notifiers {
    std::function<void(const std::string &)> option;
    std::function<void()> select;
    std::function<void()> commit;
};
std::shared_ptr<void> connect(RimeSid sid, Notifiers n);

// rime::KeyEvent(keycode, mask).repr()，例如 "Control+j"、"space"、"a"
std::string key_repr(int keycode, int mask);

// Suzu 的处理器拒绝了按键（相当于 Rime 的 kRejected）：照 Rime 引擎的做法记进上屏历史并发出未处理按键通知。
// Memory 靠这个通知在上屏后紧接着退格时撤销刚学的词
void key_rejected(RimeSid sid, int keycode, int mask);

// 工具直接上屏（Lua 的 engine:commit_text）：与 librime 的 Engine::CommitText 相同，记一条 raw 上屏记录
void record_raw_commit(RimeSid sid, const std::string & text);

// 组合第一段是否带这个标签
bool first_segment_has_tag(RimeSid sid, const std::string & tag);

// 当前段落菜单里第 index 个候选的文字（选词前对照工具有没有改写它）；取不到时为空
std::optional<std::string> menu_candidate_text(RimeSid sid, size_t index);

// 当前 Menu 的标识：Rime 每次重新翻译都会新建 Menu，标识变了才需要重跑 Suzu 的管线。没有菜单时为 nullptr
const void * menu_identity(RimeSid sid);

// 辅码选词后处理（原 search.lua 的 select_notifier）：输入含 search_key 时，若前面仍有未转换拼音则保留引导符，否则直接上屏
void handle_search_select(RimeSid sid, const std::string & search_key);

// 注册过渡期的原生 Rime 占位组件（suzu_native_slot）。必须在创建任何 Rime 会话之前调用（rime_core_init）
void register_components();

// 最近一条上屏记录
std::optional<logic::CommitRecord> last_commit(RimeSid sid);

// 选了 Suzu 生成的候选：覆盖到输入末尾时算出上屏文字（之前已确认各段 + 候选文字）并写进上屏记录，
// 组合不清空（调用方跑完上屏钩子再清）；候选只覆盖前一段时不上屏，返回剩余输入
struct SuzuCommit {
    std::string committed;   // 上屏的文字（为空表示没有上屏）
    std::string rest_input;  // 候选之后还没处理的输入
    std::string prefix;      // 候选之前已确认段落的文字
};
SuzuCommit take_suzu_candidate(RimeSid sid, const logic::Cand & c);

// 用户词库误删词（commits < 0）查询与恢复：通过进程内 UserDictionaryComponent 的共享 db_pool_ 访问，
// 不另开 LevelDB，不绕过 UserDictionary 内存缓存。只读路径不提交会话事务（保留上屏后的退格撤回）。
struct DeletedWordEntry {
    std::string dict;      // 词库名，如 "suzu" / "rime_ice"
    std::string code;      // 规范化显示与搜索用编码（去首尾空白），如 "ni hao"
    std::string raw_code;  // LevelDB key 中 '\t' 之前的原始编码，如 "ni hao "
    std::string text;      // 词条文本
};

struct DeletedDictScan {
    std::string dict;
    std::string tick;
    bool readonly = false;
    bool readable = false;
    bool aborted = false;  // 扫描中进入部署或维护，结果不完整
    std::vector<DeletedWordEntry> entries;
};

struct UserDictPeek {
    bool exists = false;    // 磁盘上有这个 .userdb
    bool loaded = false;    // 已被会话加载（此时 tick、readonly 有效）
    bool readonly = false;
    std::string tick;
};

// 查看词库是否已被会话加载及其当前 tick。不打开未加载的词库，不提交事务。调用方持有 rime_mu。
UserDictPeek peek_user_dict(const std::string & user_data_dir, const std::string & dict_name);

// 扫描单个用户词库里所有 commits < 0 的记录。调用方不得持有 rime_mu：函数按批加锁，批间放开。
// should_abort 在持锁时调用，返回 true 时中止（如进入维护）。
DeletedDictScan scan_deleted_words_in_dict(const std::string & user_data_dir, const std::string & dict_name,
                                           std::mutex & rime_mu, const std::function<bool()> & should_abort);

// 释放只读路径挂起的词库句柄：会话事务结束后释放；force 时一律释放（部署、同步、关闭前）。调用方持有 rime_mu。
void release_idle_user_dict_handles(bool force);

struct RestoreWordResult {
    enum class Code {
        Ok,
        AlreadyRestored,
        NotFound,
        ReadOnly,
        IoError,
    };
    Code code = Code::IoError;
    std::string normalized_code;
    std::string error;
};

// 按词库 + raw_code + text 精确恢复一条已删除记录。调用方持有 rime_mu。
RestoreWordResult restore_deleted_word(const std::string & user_data_dir, const std::string & dict_name,
                                       const std::string & raw_code, const std::string & text);

}  // namespace suzu::input::native
