// 不参与重排的候选：先取出来，排完后放回原处
#pragma once
#include <algorithm>
#include <string>
#include <vector>

#include "logic/candidate.h"

namespace suzu::logic {

struct MappedCand {
    Cand c;
    std::string anchor;  // 词键：插在这个词后
    bool head = false;   // 拼音键：插在首选后
};

// 把候选映射放回排好的候选里：拼音键的放在首选后，词键的放在锚点词后（锚点没了就放到最后）。
// 同文字的候选已排在目标位置之前就不再放，排在之后的去掉（只留映射的这一个）
inline std::vector<Cand> place_mapped(std::vector<Cand> cap, const std::vector<MappedCand> & mapped) {
    for (const auto & m : mapped) {
        size_t pos = cap.size();
        if (m.head) {
            pos = cap.empty() ? 0 : 1;
            while (pos < cap.size() && cap[pos].type == "emoji_custom_head") pos++;
        } else {
            for (size_t i = 0; i < cap.size(); i++) {
                if (cap[i].text == m.anchor) {
                    pos = i + 1;
                    while (pos < cap.size() && cap[pos].type == "emoji_custom") pos++;
                    break;
                }
            }
        }
        bool before = false;
        for (size_t i = 0; i < pos && i < cap.size(); i++) {
            if (cap[i].text == m.c.text) { before = true; break; }
        }
        if (before) continue;
        for (size_t i = cap.size(); i-- > pos;) {
            if (cap[i].text == m.c.text) cap.erase(cap.begin() + static_cast<std::ptrdiff_t>(i));
        }
        cap.insert(cap.begin() + static_cast<std::ptrdiff_t>(std::min(pos, cap.size())), m.c);
    }
    return cap;
}

}  // namespace suzu::logic
