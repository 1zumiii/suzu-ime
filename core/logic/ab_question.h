// 正反问句候选（原 ab_question_translator.lua）：输入 haobuhao 时给出“好不好”。
// 只从常用谓语生成，反查每个字的读音，排除简拼、模糊音或补全得来的词。
#pragma once
#include <string>
#include <vector>

#include "logic/candidate.h"
#include "logic/host.h"

namespace suzu::logic {

class AbQuestion {
public:
    explicit AbQuestion(SessionHost & host);
    void init();
    // 段有 abc 标签时调用；返回要追加的候选
    std::vector<Cand> translate(const std::string & input, size_t seg_start, size_t seg_end);

private:
    bool matches_spelling(const std::string & text, const std::string & input, const std::string * first);
    void lookup(const std::string & input, const std::string * first, const std::string & negation,
                std::vector<std::string> & out, std::vector<std::pair<std::string, bool>> & seen);
    SessionHost & host_;
    bool question_ = false, negated_ = false, ready_ = false;
    std::string dict_;
};

}  // namespace suzu::logic
