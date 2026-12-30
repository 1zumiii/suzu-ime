// 进程里只有一个输入会话的前端（安卓）用的接口。把后端、会话、配置与用户词典收成普通的 C++ 函数，JNI 只做类型转换。
// 不依赖推理运行时与 JNI，桌面上就能测（tests/mobile_host_test.cpp）。
// 推理后端由前端实现 native/ai_link.h。
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "backend/snapshot_builder.h"
#include "suzu_core.h"

namespace suzu::session { class FlatConfig; }

namespace suzu::input::mobile {

// 编号与 Kotlin 的 RimeMessage.MessageType 一致。
// Schema 为“ID/名称”，Option 为“名字”或“!名字”（关），Deploy 为 start、success、failure。
// 改了文件自动换上时只有 Schema；Deploy 只回应 start() 与 sync()
enum class Notice { Schema = 1, Option = 2, Deploy = 3 };
// Option 在调用方的线程上通知，此时调用还没返回；Schema 与 Deploy 可能来自后台线程。通知里可以再调 Host 的函数
using Listener = std::function<void(Notice, const std::string &)>;

class Host {
public:
    Host(std::string shared_dir, std::string user_dir, std::string version, Listener listener);
    ~Host();
    Host(const Host &) = delete;
    Host & operator=(const Host &) = delete;

    // 在后台合并配置、准备词典，好了换上并通知 Deploy。已经在运行时丢掉组合重新准备：什么都没变时很快，也会通知。
    // 第一次启动不通知 start：平时一眨眼就好，前端等久了再提示
    void start(bool force_index = false);
    std::string error();                        // 最近一次没成功的原因
    // 等后台线程结束，保存用户词。之后再调用别的函数都得到空结果
    void stop();
    // 让各设备的用户词互相并入，并写出本机快照。结果同样用 Deploy 通知；没能开始时返回 false
    bool sync();
    // 离线同步在内存里交换词频，见 sync/folder_sync.h。引擎停着或还没准备好时返回 SUZU_E_NOT_READY
    SuzuStatus exchange_words(const std::string * remote, std::string * before, std::string * after, uint64_t * tick);

    // ---- 按键。引擎还没准备好时最多等 3 秒
    bool key(int code, int mods);
    // 依次按下，花括号里是键名：{Escape}ni'hao。写法不对时一个键都不按，返回 false
    bool keys(const std::string & sequence);

    // ---- 候选。下标都从整列的第一个算起
    std::vector<std::pair<std::string, std::string>> candidates(size_t start, size_t limit);   // 文字与注释
    int highlighted();                          // 没有候选时为 -1
    bool select(size_t index);
    bool forget(size_t index);                  // 删除学到的词
    bool act(size_t index, const std::string & action);   // pin、hide、reduce
    bool page(bool backward);

    // ---- 组合
    bool commit();                              // 上屏高亮的候选；没有组合时返回 false
    void clear();
    void set_caret(int pos);                    // 按编码的字节计
    int caret();
    std::string input();                        // 整段编码
    SnapshotData view();                        // 不含上屏文字。引擎没准备好时方案 ID 与名称为 .default
    std::string take_commit();                  // 还没取走的上屏文字

    // ---- 超时补刷：这一键有模型请求超时，结果会在后台算完。过一会儿带着这里给的编号重排一次
    uint64_t late();                            // 不需要补刷时为 0
    bool refresh(uint64_t query);               // 输入变过、用户动过候选时不做，返回 false

    void set_option(const std::string & name, bool value);
    bool option(const std::string & name);
    void host_edit(int kind, int count);        // 组合之外的编辑，kind 为 SUZU_HOST_EDIT_*

    // ---- 配置。id 为方案 ID 或 default；没有时返回空
    std::shared_ptr<const session::FlatConfig> config(const std::string & id);

    // ---- 小黑屋，JSON 与 suzu_core.h 的同名接口相同
    std::string deleted_words(const std::string & query, int offset, int limit);
    std::string restore_deleted(const std::string & dict, const std::string & raw_code, const std::string & text);

    // ---- 动态个人词汇，同上
    std::string phrases(const SuzuPhraseFilter & filter, int offset, int limit);
    int remove_phrases(const std::string & items);   // 返回删掉几条，失败为 -1；下同
    int remove_phrases_matching(const SuzuPhraseFilter & filter, const std::string & keep);
    bool clear_phrases();

    // ---- 用户词典管理。返回词条数，失败为 -1
    std::vector<std::string> dictionaries();
    bool backup(const std::string & dict);      // 写到同步目录里本机的位置
    int restore(const std::string & file);
    int export_text(const std::string & dict, const std::string & file);
    int import_text(const std::string & dict, const std::string & file);
    int import_old(const std::string & dict);   // 用户目录里旧方案留下的词库

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace suzu::input::mobile
