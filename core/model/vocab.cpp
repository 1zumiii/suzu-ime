#include "model/vocab.h"

#include <fstream>

namespace suzu {

int Vocab::utf8_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 6) return 2;
    if ((c >> 4) == 14) return 3;
    if ((c >> 3) == 30) return 4;
    return 1;
}

bool Vocab::load(const std::string & path, std::string * err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (err) *err = "vocab unreadable: " + path;
        return false;
    }
    map_.clear();
    pieces_.clear();
    std::string line;
    Token id = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        map_.emplace(line, id++);   // 重复的行保留第一次出现的编号
        pieces_.push_back(line);
    }
    size_ = (size_t)id;
    if (size_ < 8) {
        if (err) *err = "vocab too small: " + std::to_string(size_) + " lines";
        return false;
    }
    return true;
}

Token Vocab::find(const std::string & p) const {
    auto it = map_.find(p);
    return it == map_.end() ? -1 : it->second;
}

Vocab Vocab::make_union(const Vocab & a, const Vocab & b, std::vector<Token> * to_a, std::vector<Token> * to_b) {
    Vocab u = a;
    u.unknown_.clear();
    to_a->clear();
    to_b->clear();
    for (size_t i = 0; i < a.pieces_.size(); i++) {
        to_a->push_back((Token)i);
        if (i <= (size_t)kBosToken) { to_b->push_back((Token)i); continue; }
        const Token tb = b.find(a.pieces_[i]);
        to_b->push_back(tb < 0 ? kUnkToken : tb);
    }
    for (size_t j = (size_t)kBosToken + 1; j < b.pieces_.size(); j++) {
        const std::string & p = b.pieces_[j];
        if (u.map_.count(p)) continue;   // a 也认识，或 b 里重复的行
        const Token id = (Token)u.pieces_.size();
        u.map_.emplace(p, id);
        u.pieces_.push_back(p);
        to_a->push_back(kUnkToken);
        to_b->push_back((Token)j);
    }
    u.size_ = u.pieces_.size();
    u.unknown_.assign(u.size_, 0);
    for (size_t t = (size_t)kBosToken + 1; t < u.size_; t++)
        u.unknown_[t] = (*to_a)[t] == kUnkToken || (*to_b)[t] == kUnkToken;
    u.unknown_[(size_t)kUnkToken] = 1;
    return u;
}

const std::string & Vocab::piece(Token id) const {
    static const std::string empty;
    return (id >= 0 && (size_t)id < pieces_.size()) ? pieces_[(size_t)id] : empty;
}

TokenSeq Vocab::encode(const std::string & text) const {
    TokenSeq out;
    const unsigned char * p = (const unsigned char *)text.data();
    const unsigned char * end = p + text.size();
    while (p < end) {
        int len = utf8_len(*p);
        if (p + len > end) len = (int)(end - p);
        auto it = map_.find(std::string((const char *)p, (size_t)len));
        out.push_back(it == map_.end() ? kUnkToken : it->second);
        p += len;
    }
    return out;
}

void Vocab::set_latin_words(const std::vector<std::string> & words) {
    latin_.clear();
    latin_end_ = (Token)size_;
    for (const auto & w : words)
        if (!w.empty() && latin_.emplace(w, latin_end_).second) latin_end_ += (Token)w.size();
}

TokenSeq Vocab::encode_text(const std::string & text) const {
    if (latin_.empty()) return encode(text);
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    TokenSeq out;
    for (size_t i = 0; i < text.size();) {
        size_t j = i;
        if (!letter(text[i])) {
            while (j < text.size() && !letter(text[j])) j++;
            const TokenSeq t = encode(text.substr(i, j - i));
            out.insert(out.end(), t.begin(), t.end());
        } else {
            std::string key;
            for (; j < text.size() && letter(text[j]); j++) key += (char)(text[j] | 0x20);
            const auto it = latin_.find(key);
            if (it == latin_.end()) {
                const TokenSeq t = encode(text.substr(i, j - i));
                out.insert(out.end(), t.begin(), t.end());
            } else {
                for (size_t k = 0; k < key.size(); k++) out.push_back(it->second + (Token)k);
            }
        }
        i = j;
    }
    return out;
}

TokenSeq Vocab::encode_context(const std::string & text, int max_chars) const {
    TokenSeq ids = encode_text(text);
    if (ids.size() < 2) return {};
    if (max_chars > 0 && (int)ids.size() > max_chars) ids.erase(ids.begin(), ids.end() - max_chars);
    ids.insert(ids.begin(), kBosToken);
    return ids;
}

TokenSeq Vocab::encode_candidate(const std::string & text) const {
    TokenSeq ids = encode(text);
    if (ids.empty()) ids.push_back(kPadToken);
    return ids;
}

}  // namespace suzu
