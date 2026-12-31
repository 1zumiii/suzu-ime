// Suzu 的字符级词表：词表文件一行一个字符，行号即编号（0 填充、1 未知、2 句首）。
// 本层只做“文字 → 编号”的确定性转换，不涉及模型与线程。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace suzu {

using Token = int32_t;
using TokenSeq = std::vector<Token>;

constexpr Token kPadToken = 0;
constexpr Token kUnkToken = 1;
constexpr Token kBosToken = 2;

class Vocab {
public:
    // 读取词表文件；失败时返回 false 并在 err 里写原因（只含路径与数字）。
    bool load(const std::string & path, std::string * err);

    size_t size() const { return size_; }

    // 按 UTF-8 字符逐个查表，查不到记 <unk>。
    TokenSeq encode(const std::string & text) const;

    // 上文：句首符 + 最后至多 max_chars 个字。不足 2 个字返回空（与训练时的最短上文一致，不重排）。
    TokenSeq encode_context(const std::string & text, int max_chars) const;

    // 上文的文字 → 编号，不加句首符、不截断。登记过的英文词（见 set_latin_words）逐字母给专用编号，其余同 encode
    TokenSeq encode_text(const std::string & text) const;

    // 登记上文里要单独认出的英文词（全小写，匹配时不计大小写，整段字母相同才算）。编号从 size() 起，每个字母一个，
    // 所以长度、截断与缓存的口径都不变；它们只出现在上文里，模型那一层必须先换成自己认识的编号
    void set_latin_words(const std::vector<std::string> & words);
    bool is_latin(Token t) const { return t >= (Token)size_ && t < latin_end_; }

    // 候选：各字的编号；空串记为一个填充符（与旧核心一致）。
    TokenSeq encode_candidate(const std::string & text) const;

    // 编号对应的字（越界返回空串）。
    const std::string & piece(Token id) const;

    // 查一个字的编号，没有返回 -1（不回落到 <unk>）
    Token find(const std::string & piece) const;

    // 要求各模型都能解码的生成词典里要当作“词表外”的编号：<unk>，以及组合词表里只有部分模型认识的字（见 make_union）。
    // 单个模型的词表只有 <unk> 一项，行为与只比较 kUnkToken 相同
    bool is_unknown(Token t) const {
        return t == kUnkToken || is_latin(t) || ((size_t)t < unknown_.size() && unknown_[(size_t)t]);
    }

    // 两个模型的组合词表（组合推理用）：a 的编号原样保留，b 独有的字接在后面。
    // to_a、to_b 把组合编号映射回各自的词表（不认识的字映射为 <unk>，0~2 号特殊符号一一对应）。
    // 只有一方认识的字仍从生成词典排除。已有候选打分由 FusedModel 按整词判断。
    static Vocab make_union(const Vocab & a, const Vocab & b, std::vector<Token> * to_a, std::vector<Token> * to_b);

    // 字表与“词表外”标记都相同（换模型时据此判断词典索引能否沿用）
    bool same_as(const Vocab & o) const { return pieces_ == o.pieces_ && unknown_ == o.unknown_; }

    // UTF-8 首字节对应的字符长度（非法字节按 1 处理，与旧核心一致）。
    static int utf8_len(unsigned char lead);

private:
    std::unordered_map<std::string, Token> map_;
    std::vector<std::string> pieces_;   // 编号 → 字
    std::vector<char> unknown_;         // 组合词表：只有部分模型认识的字（单个模型为空）
    size_t size_ = 0;
    std::unordered_map<std::string, Token> latin_;   // 英文词 → 首字母的编号
    Token latin_end_ = 0;
};

}  // namespace suzu
