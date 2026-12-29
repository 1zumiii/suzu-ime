// 完整的输入会话：core/input 的会话，加上 Suzu 的工具、最近使用、个人习惯与 AI 重排。不依赖 Rime。
// 输入状态只有 input::Session 一份；这里负责把它展示成业务层看到的 SessionHost，并转发按键与通知。
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "input/session.h"
#include "logic/ai_backend.h"
#include "logic/context_text.h"
#include "logic/host.h"
#include "logic/shared.h"
#include "session/tables.h"

namespace suzu::session {

// 从方案配置取会话选项：每页候选数、标点表、识别规则、开始组合的键。没有写的用默认值
// 随“输入工具”开关变的两项：识别规则与辅码键。设置改了由会话重读
struct ToolRules {
    input::Recognizer recognizer;
    char aux_key = 0;
};
ToolRules read_tool_rules(const logic::ConfigReader & config);
input::Options read_options(const logic::ConfigReader & config, std::shared_ptr<const Tables> tables = nullptr,
                            const logic::ConfigReader * base = nullptr);   // base 是 default.yaml

struct Env {
    std::string schema_id = "rime_ice";
    std::string user_dir, shared_dir;
    std::shared_ptr<const logic::ConfigReader> config;
    std::shared_ptr<const Tables> tables;                             // 可以为空：没有短语、英文、Emoji 等
    logic::AiBackend * ai = nullptr;                                  // 可以为空：没有推理后端
    std::function<void(const std::string & name, const std::string & value)> property;   // 业务层给前端的通知（需要刷新等）
};

class PipelineSession {
public:
    // state 由同一进程的会话共用，与现有核心相同
    PipelineSession(input::Core & core, logic::SessionState & state, Env env);
    ~PipelineSession();

    input::Output key(int code, int mods, bool without_model = false);   // without_model：这一次查询不问模型，之后用 refresh 补上
    input::Output select(uint64_t page_token, int index);
    input::Output highlight(uint64_t page_token, int index);
    input::Output forget(uint64_t page_token, int index);
    input::Output act(uint64_t page_token, int index, const std::string & action);   // 置顶、隐藏等工具动作
    std::vector<std::pair<std::string, std::string>> list(size_t start, size_t limit);   // 整列候选的文字与注释，见 input::Session
    uint64_t token_of(size_t index);
    input::Output set_caret(uint32_t pos);
    input::Output blur(input::Blur how = input::Blur::CommitRaw);
    input::Output refresh(uint64_t query_id);                         // 模型结果回来后重排
    input::Output view() const;
    void receipt(uint64_t commit_id, bool ok);                        // 宿主回执。成功才学习用户词与“最近使用”

    bool option(const std::string & name) const;
    bool ascii_by_caps() const;
    input::Output set_option(const std::string & name, bool value);
    void host_edit(logic::EditKey kind, int count);                   // 组合之外、宿主里发生的编辑

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace suzu::session
