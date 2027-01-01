// 语音输入：边收录音边断句，一句说完就识别并纠错。不加锁，由一个工作线程使用
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "voice/corrector.h"

namespace suzu::voice {

class Recognizer {
public:
    // corrector 为空时只识别，不纠错
    static std::unique_ptr<Recognizer> load(const std::string & asr_path, const std::string & vad_path, int n_threads,
                                            std::unique_ptr<Corrector> corrector, std::string * err);
    ~Recognizer();

    // 收一段录音（16 kHz 单声道），返回其间说完的句子，没有时为空。识别在本次调用里完成
    std::string feed(const int16_t * pcm, size_t n);

    // 这一句到目前为止听到的文字，还会变。隔一小段录音才重新识别一次，没有新结果时为空。
    // 每次都从这一句的开头识别，录音积压时不要调用
    std::string partial();

    // 录音结束，返回最后没说完的一句
    std::string finish();

    // 丢掉没识别的录音和上文，准备听新的一次
    void reset();

    // 正在说话，或说过的话还没断句
    bool pending() const { return spoke_; }

private:
    Recognizer() = default;
    void step(const float * frame, std::string * out);
    std::string recognize(bool more_to_come);
    Corrector::Hypotheses hear(const std::vector<float> & audio, unsigned beam) const;

    void * asr_ = nullptr;
    std::unique_ptr<Corrector> corrector_;
    std::vector<float> rest_, turn_;      // 不足一帧的录音；这一句的录音
    std::u32string previous_;
    bool spoke_ = false, done_ = false;
    int voiced_ = 0, quiet_ = 0;          // 这一句里说话、停顿的帧数
    size_t tried_ = 0, wait_ = 0;         // 上次识别到哪里，再等多少录音才重新识别
    std::string shown_;                   // 上次给出的文字
};

}  // namespace suzu::voice
