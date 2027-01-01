// 语音识别后纠错：识别候选加上同音、近音词组成词图，由语言模型和识别分一起挑句，按最小期望字错决定改不改
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "model/suzu_model.h"
#include "voice/pinyin_dict.h"

namespace suzu::voice {

struct CorrectorOptions {
    std::string model_path, vocab_path;
    std::vector<std::string> dictionaries;
    std::string dictionary_cache;
    int n_threads = 4;
};

class Corrector {
public:
    static std::unique_ptr<Corrector> load(const CorrectorOptions & opt, std::string * err);

    // 识别结果与总分（对数概率），从高到低
    using Hypotheses = std::vector<std::pair<std::string, double>>;

    // 返回纠正后的文字，不需要改时原样返回识别的首选。previous 是上一句的 heard，没有上一句时为空；
    // heard 收到本句不带标点的首选文字，留给下一句
    std::string correct(const Hypotheses & hypotheses, const std::u32string & previous, std::u32string * heard);

private:
    struct Sentence;
    struct Path;
    void add_sound_alikes(Sentence & s) const;
    bool search(const TokenSeq & context, Sentence & s);
    bool score(const TokenSeq & context, Sentence & s);
    TokenSeq context_tokens(const std::u32string & previous, size_t room) const;

    std::unique_ptr<SuzuModel> model_;
    PinyinDict dict_;
};

}  // namespace suzu::voice
