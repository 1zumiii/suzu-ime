// Rime 对象到业务层数据的转换（从 rime_cxx.cpp 拆出）。只给 rime_cxx.cpp 用
#pragma once
#include <string>

#include "logic/candidate.h"   // 业务层头文件在 rime_api.h 之前（它把 Bool/True/False 定义成宏）

#include <rime_api.h>          // 定义 RIME_DLL，Rime 的 C++ 头文件要用
#include <rime/candidate.h>
#include <rime/composition.h>
#include <rime/context.h>

namespace suzu::input::native {

inline logic::Cand to_cand(const rime::an<rime::Candidate> & c, int src) {
    logic::Cand x;
    x.text = c->text();
    x.type = c->type();
    x.comment = c->comment();
    x.preedit = c->preedit();
    x.start = c->start();
    x.end = c->end();
    x.quality = c->quality();
    x.src = src;
    return x;
}

// 分段选词：组合里当前段（最后一段）之前已经选定的文字。
// 当前段之前有没选定的段时拼不出连续的文字，返回空
inline std::string confirmed_text_of(const rime::Context * c) {
    if (!c) return {};
    const auto & comp = c->composition();
    std::string out;
    for (size_t i = 0; i + 1 < comp.size(); ++i) {
        if (comp[i].status < rime::Segment::kSelected) return {};
        auto cand = comp[i].GetSelectedCandidate();
        if (!cand) return {};
        out += cand->text();
    }
    return out;
}

}  // namespace suzu::input::native
