// 新引擎在本进程里的一份实例：只读的方案资源（配置、词典索引、各种表）加上用户词，以及它的会话。
// 不包含 librime 的类型。同一个引擎及其全部会话由调用方串行访问。
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "input/session.h"
#include "hollow/legacy_words.h"
#include "config/loader.h"
#include "logic/ai_backend.h"
#include "logic/shared.h"
#include "backend/snapshot_builder.h"
#include "session/code_schemes.h"
#include "session/flat_config.h"
#include "session/pipeline_session.h"
#include "session/tables.h"

namespace suzu::input::hollow {

// 由一份部署好的配置准备出来，之后只读。可以在后台线程上准备
struct Assets {
    std::string user_dir, shared_dir, schema_id, schema_name, dict;
    std::string english;                                       // 英文词典名；不学习英文词时为空
    std::shared_ptr<const session::FlatConfig> config;
    std::shared_ptr<const WordIndex> words;
    std::shared_ptr<const Spelling> spelling;
    std::shared_ptr<const session::Tables> tables;
    session::CodeScheme code;                                  // 选了码表方案时才有；拼音词库照样准备，反查与混输要用
    bool mixed_pinyin = false;
    std::shared_ptr<PathScorer> grammar;                       // 没装语法模型时为空
    Options options;
    std::vector<std::pair<std::string, bool>> switches;        // 方案里带初值的开关
    std::vector<std::string> kept;                             // 切换后要记住的开关（default.yaml 的 switcher/save_options）
    std::vector<std::pair<std::string, bool>> old_kept;        // 旧引擎记在 user.yaml 里的值
    std::vector<std::string> options_all;                      // 方案里出现的全部开关
    std::string yaml;                                          // 合并后的方案
    std::vector<std::string> indexes;                          // 用到的索引文件名
};
std::string index_dir(const std::string & user_dir);
// 用户目录里的文件用到什么程度
enum class Overrides {
    All,             // 与内置同名的文件以用户目录的为准
    PatchesOnly,     // 与内置同名的以内置的为准；设置、补丁、导入的词库只在用户目录里有，照用
    None,            // 配置与词典只用内置的
};
// 合并配置并准备好资源。watch 收到用过与找过的全部文件，失败时也有：变了就该重新准备。
// notes 收到不影响使用、但该让用户知道的问题（例如某个补丁文件写错了）
std::shared_ptr<Assets> load_assets(const std::string & user_dir, const std::string & shared_dir, Overrides how,
                                    std::vector<config::Source> * watch, std::vector<std::string> * notes, std::string * err);
// 见 suzu_prebuild_index
bool prebuild_index(const std::string & user_dir, const std::string & shared_dir, const std::string & installed_dir);
// 先写临时文件再换上
bool write_file(const std::string & path, const std::string & text);
// 词典里有没有这个词。code 是不带空格的全拼
bool has_word(const WordIndex & words, const std::string & code, const std::string & text);

// 同步目录可能在网盘或已经断开的网络位置上，看一眼就要等几十秒。所以碰它的都分成几步：
// Engine 的方法持有 rime_mu 时调用，只读写内存和用户目录；其余几个函数碰同步目录，不能持锁调用。

// 从本机自己的快照补回丢失的用户词
struct Recovery {
    struct Dict {
        std::string name, prefix;
        bool wanted;             // 用户词是空的，或刚导入的旧词库不全：不管快照新不新都要
        LegacyWords found;
    };
    std::string user_dir;
    uint64_t tick = 0;
    std::vector<Dict> dicts;
    bool reached = true;         // 同步目录连得上。连不上时等于没看过
};
void read_snapshots(Recovery & r);

// 与别的设备的快照同步：并入它们的，再写出自己的
struct SyncJob {
    struct Peer { std::string mark, hash; LegacyWords words; };
    struct Dict { std::string name, prefix; std::vector<Peer> peers; std::string own; };
    std::string sync_dir, own_id, marks_file;
    std::map<std::string, std::string> marks;
    uint64_t tick = 0;
    std::vector<Dict> dicts;
    bool ok = true, changed = false;
};
void read_peers(SyncJob & job);
bool write_own(SyncJob & job);

class Engine {
public:
    Engine(std::shared_ptr<const Assets> assets, logic::SessionState & state, logic::AiBackend * ai);

    const Assets & assets() const { return *assets_; }
    Core & core() { return core_; }
    logic::SessionState & state() { return state_; }
    logic::AiBackend * ai() const { return ai_; }

    // 用户切换过、要跨重启保留的开关
    const std::map<std::string, bool> & kept() const { return kept_; }
    void keep(const std::string & option, bool value);
    // 旧用户词库自上次导入后有变化时并入
    void import_legacy();
    // 还没看过快照的词典，看过的记进 seen；都看过了时 dicts 为空
    Recovery plan_recovery(std::set<std::string> & seen);
    void recover(const Recovery & r, std::set<std::string> & seen);   // 同步目录没连上的从 seen 里划掉，下次再看
    // 依次是 begin_sync、read_peers、merge_peers、write_own。不能同步时为空
    std::optional<SyncJob> begin_sync(const std::string & sync_dir, const std::string & own_id);
    void merge_peers(SyncJob & job);
    // 离线同步：拼音词直接在内存里交换，不碰同步目录。取出并入前的、并入 remote（可为空）、取出并入后的，一次做完
    bool exchange_words(const LegacyWords * remote, std::string * before, std::string * after, uint64_t * tick);
    // 手机端的用户词典管理页。name 见 dicts()，拼音词典之外的名字都不认；返回词条数，失败为 -1
    std::vector<std::pair<std::string, std::string>> dicts() const;   // 词典名与它的词在读音前的标记
    bool backup(const std::string & name, const std::string & path, const std::string & own_id) const;   // 写一份快照
    int restore(const std::string & path);                     // 并入快照。别的设备上主词典名可能不同，除英文外都并进拼音词
    int export_text(const std::string & name, const std::string & path) const;   // 每行“词、读音、次数”
    int import_text(const std::string & name, const std::string & path);
    int import_old(const std::string & name);                  // 并入用户目录里旧引擎的词库，名字不必在 dicts() 里
    std::string status_fields() const;                         // 诊断用的 JSON 字段，只有数字与状态

private:
    std::string file(const std::string & name) const;
    std::shared_ptr<const Assets> assets_;
    logic::SessionState & state_;
    logic::AiBackend * ai_;
    Core core_;
    std::map<std::string, bool> kept_;
    size_t imported_ = 0, skipped_ = 0;
    std::vector<std::string> lost_;                            // 这次导入的旧词库不全的词典
    std::string error_;
};

// 一个输入框。把新会话的输出换成 C 接口的快照
class Session {
public:
    explicit Session(std::shared_ptr<Engine> engine);
    ~Session();

    void key(int code, int mods, bool without_model = false);
    bool unranked() const { return unranked_; }                // 眼前的候选没经过模型，值得用 refresh 补排
    bool select(uint64_t page_token, int index);
    bool highlight(uint64_t page_token, int index);
    bool forget(uint64_t page_token, int index);
    bool act(uint64_t page_token, int index, const std::string & action);   // 置顶、隐藏、降频
    // 整列候选，见 input::Session
    std::vector<std::pair<std::string, std::string>> list(size_t start, size_t limit) { return s_.list(start, limit); }
    uint64_t token_of(size_t index) { return s_.token_of(index); }
    void page(bool backward);
    void leave(Blur how);
    void set_caret(int raw_pos);                               // 位置按整段编码的字节计
    bool late() const { return late_; }                        // 这次排序有模型请求超时，后台算完后值得重排
    uint64_t query_id() const { return last_.query_id; }
    int caret() const { return static_cast<int>(last_.raw.size() - last_.rest.size() + last_.caret); }   // 按整段编码的字节计
    bool refresh();                                            // 组合没被用户动过时按原输入重排
    void host_edit(logic::EditKey kind, int count);
    bool option(const std::string & name) const { return s_.option(name); }
    bool ascii_by_caps() const { return s_.ascii_by_caps(); }
    void set_option(const std::string & name, bool value);
    void commit_result(uint64_t commit_id, bool ok);
    // 上屏的结果没有回报时，会话的下一次操作视为成功
    void settle();

    bool composing() const { return last_.policy.composing; }
    bool handled() const { return handled_; }
    uint64_t page_token() const { return last_.page_token; }
    SnapshotData snapshot(bool handled);                       // 取走还没给出去的上屏文字

private:
    bool take(Output o);

    std::shared_ptr<Engine> engine_;
    bool unranked_ = false;
    bool late_ = false;                                        // 会话创建时就可能写到
    session::PipelineSession s_;
    Snapshot last_;
    bool handled_ = false;
    std::string commit_;                                       // 还没给出去的上屏文字
    uint64_t commit_id_ = 0;
    std::vector<uint64_t> waiting_;                            // 等回报的提交号
};

}  // namespace suzu::input::hollow
