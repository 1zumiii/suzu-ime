// 输入事件流（原 input_log.lua，默认关闭）。只记事实：选词、上屏、删除、失步。
// 开关：用户目录里存在空文件 input_log.enabled。文件只在本机：input_log.jsonl，超过 2 MB 分卷压缩，
// 分卷保留 input_log_days 天，过期的在会话启动时删除。每个会话（输入框）一个实例。
// 事件格式（公共字段 v、t、q、s、k）与 tools/input_log.py 对应。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "logic/candidate.h"
#include "logic/json.h"
#include "logic/select_info.h"
#include "logic/shared.h"

namespace suzu::logic {

class InputLog {
public:
    // 用户目录里没有 input_log.enabled 时返回空。history 为会话开始时的上屏记录（只建快照，不记录）
    static std::unique_ptr<InputLog> attach(const std::string & user_dir, int days,
                                            const std::vector<CommitRecord> & history, bool no_log);

    // 选词通知：先记下此前的上屏，再记 sel 事件
    void on_select(const std::vector<CommitRecord> & history, const std::optional<Selection> & s, bool ai_on,
                   bool no_log);
    void on_commit(const std::vector<CommitRecord> & history, bool no_log);
    // 点击或拖动光标后清上文时：记一次失步。在清空之前调用，顺带记下这次清空实际作废了什么（只有数字）
    void note_reset(bool no_log, const SessionState & st);
    // 每次按键（按键抬起不调用）
    void on_key(const std::vector<CommitRecord> & history, const std::string & input, const std::string & repr,
                bool ascii_mode, bool no_log);

    // 不含汉字时，含字母或数字（含全角）就不记内容；非法 UTF-8 时 ok 为 false
    static bool alnum_only(const std::string & s, bool & ok);

private:
    void write(JValue ev, bool no_log);
    void flush_commits(const std::vector<CommitRecord> & cur, bool quiet, bool no_log);

    std::string path_, index_, sid_;
    int64_t q_ = 0;
    std::vector<CommitRecord> snap_;
    bool ascii_ = false;
};

}  // namespace suzu::logic
