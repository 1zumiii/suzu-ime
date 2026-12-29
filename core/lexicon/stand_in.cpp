#include "lexicon/stand_in.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "lexicon/lexicon.h"

namespace suzu {

bool StandIns::load(const std::string & path) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (line.empty() || line[0] == '#' || tab == std::string::npos || tab == 0) continue;
        const auto split = [](const std::string & s) {
            std::vector<std::string> v;
            for (size_t p = 0; p <= s.size();) {
                const size_t q = std::min(s.find('|', p), s.size());
                if (q > p) v.push_back(s.substr(p, q - p));
                p = q + 1;
            }
            return v;
        };
        const std::string surface = line.substr(0, tab);
        const size_t tab2 = std::min(line.find('\t', tab + 1), line.size());
        set(surface, split(line.substr(tab + 1, tab2 - tab - 1)));
        std::vector<float> usage;
        if (tab2 < line.size()) for (const auto & s : split(line.substr(tab2 + 1))) usage.push_back(std::strtof(s.c_str(), nullptr));
        usage_[surface] = std::move(usage);
    }
    return true;
}

void StandIns::set(const std::string & surface, std::vector<std::string> meanings) {
    if (!surface.empty() && !meanings.empty()) map_[surface] = std::move(meanings);
}

const std::vector<std::string> * StandIns::find(const std::string & surface) const {
    const auto it = map_.find(surface);
    return it == map_.end() ? nullptr : &it->second;
}

double StandIns::usage(const std::string & surface, size_t i) const {
    const auto it = usage_.find(surface);
    return it == usage_.end() || i >= it->second.size() ? 0 : it->second[i];
}

bool StandIns::expand(const LatticeWord & w, const ModelBinding & model, std::vector<LatticeWord> * out) const {
    const auto * meanings = find(w.text);
    if (!meanings) return false;
    bool any = false;
    for (const auto & m : *meanings) {
        TokenSeq tokens;
        if (!model.encode_text(m, &tokens)) continue;
        any = true;
        if (!out) break;
        LatticeWord v = w;
        v.tokens = std::move(tokens);
        v.prior = 0;
        out->push_back(std::move(v));
    }
    return any;
}

bool StandIns::covers_latin(const std::string & text, const ModelBinding & model) const {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    bool any = false;
    for (size_t i = 0; i < text.size();) {
        if (!letter(text[i])) { i++; continue; }
        LatticeWord w;
        while (i < text.size() && letter(text[i])) w.text += text[i++];
        if (!expand(w, model, nullptr)) return false;
        any = true;
    }
    return any;
}

}  // namespace suzu
