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

// 用户给这串编码设了候选映射
inline bool mapped_code(const std::vector<MappedCand> & mapped) {
    return std::any_of(mapped.begin(), mapped.end(), [](const MappedCand & m) { return m.c.type == "emoji_custom_head"; });
}

// 把候选映射放回排好的候选里：拼音键的放在首选后，词键的放在锚点词后（锚点没了就放到最后）。
// 同文字的候选已排在目标位置之前就不再放，排在之后的去掉（只留映射的这一个）
inline std::vector<Cand> place_mapped(std::vector<Cand> cap, const std::vector<MappedCand> & mapped) {
    for (const auto & m : mapped) {
        // 词图认出英文的整句依次往后放；模型给出的那一句已在最前时，排在它后面
        const bool latin = latin_sentence(m.c);
        const auto held = [&](const Cand & c) { return latin ? mixes_letters(c.text) : keeps_place(c); };
        // 置顶的词在最前面；基础候选里取出来的（英文词、中英连写）最早排在它们后面
        const size_t pins = m.c.base ? static_cast<size_t>(std::find_if(cap.begin(), cap.end(), [](const Cand & c) { return !c.pinned; }) - cap.begin()) : 0;
        size_t pos = cap.size();
        if (m.anchor.empty() && m.c.base)
            pos = static_cast<size_t>(std::find_if_not(cap.begin() + static_cast<std::ptrdiff_t>(pins), cap.end(), held) - cap.begin());
        if (m.head) {
            pos = cap.empty() ? 0 : 1;
            if (m.c.after_first) while (pos < cap.size() && cap[pos].pinned) pos++;
            while (pos < cap.size() && (cap[pos].type == "emoji_custom_head" || cap[pos].after_first)) pos++;
        } else {
            for (size_t i = 0; i < cap.size(); i++) {
                if (cap[i].text == m.anchor) {
                    pos = i + 1;
                    while (pos < cap.size() && (pos < pins || held(cap[pos]))) pos++;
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
