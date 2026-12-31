// AI 重排过滤器（原 ai_rerank_filter.lua，统一排序部分）。放在过滤链最后。
// 一次过滤：适配层逐个拉取候选交给 begin()，拿到重排后的前段；scan_limit 之后的候选逐个问 keep_tail()。
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/candidate.h"
#include "logic/filter_config.h"
#include "logic/host.h"
#include "logic/shared.h"

namespace suzu::logic {

class RerankFilter {
public:
    RerankFilter(SessionHost & host, SessionState & st, AiBackend * ai);

    // pull 返回下一个上游候选；没有了返回空。返回要先输出的候选
    std::vector<Cand> begin(const std::function<std::optional<Cand>()> & pull);
    // scan_limit 之后的候选：画不出的字与多余的长句不输出
    bool keep_tail(const Cand & c);

    const FilterConfig & config();
    // 上文（经 app_ctx 时为宿主光标前文字），去掉空白前的原文
    std::string context_text();

    // 测试用
    static void reset_configs();
    bool is_fuzzy(const Cand & c, const std::string & input);

private:
    struct Impl;
    SessionHost & host_;
    SessionState & st_;
    AiBackend * ai_;
    const FilterConfig * cfg_ = nullptr;
    int long_seen_ = 0;
    int sentence_seen_ = 0;
    std::string input_now_;
    bool tail_glyph_ = false;
    bool keep_tail_long(const Cand & c);
};

// 光标前看得到的上文：宿主文字或本会话的上屏历史，不含续接的部分
std::string visible_context(SessionHost & host, SessionState & st, AiBackend * ai, const std::string & extra = "");

// 取 RerankFilter 与处理器共用的上文（原 _G.ai_rerank_context_get）：看得到的上文太短时接上刚打过的文字
std::string session_context(SessionHost & host, SessionState & st, AiBackend * ai, const std::string & extra = "");

// 作用域内的预解码与打分带上可见文字，供带记忆的精排用；离开时撤掉。受限输入框里不给，既不读也不用
class SeenScope {
public:
    SeenScope(SessionHost & host, SessionState & st, AiBackend * ai, const std::string & extra);
    ~SeenScope() { if (ai_) ai_->set_seen("", 0); }
    SeenScope(const SeenScope &) = delete;
    SeenScope & operator=(const SeenScope &) = delete;

private:
    AiBackend * ai_ = nullptr;
};

// 组字过程中的有效上文：session_context 再接上分段选词已选定、未上屏的文字。
// 排序、预解码与缓存都用它；上屏通知里组合还没清空，按上屏文字算，不能再接一次
inline std::string live_context(SessionHost & host, SessionState & st, AiBackend * ai) {
    return session_context(host, st, ai, host.confirmed_text());
}

}  // namespace suzu::logic
