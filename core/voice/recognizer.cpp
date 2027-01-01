#include "voice/recognizer.h"

#include <algorithm>
#include <chrono>

#include "voice/text.h"

// TinyASR，接口见 voice/tinyasr/suzu.patch
extern "C" {
struct SuzuAsr;
SuzuAsr * suzu_asr_load(const char * asr, const char * vad, uint32_t threads);
void suzu_asr_free(SuzuAsr * v);
void suzu_asr_reset(SuzuAsr * v);
bool suzu_asr_speaking(SuzuAsr * v, const float * pcm);
float suzu_asr_finished(const SuzuAsr * v, const float * pcm, size_t n);
void suzu_asr_recognize(const SuzuAsr * v, const float * pcm, size_t n, uint32_t beam,
                        void (*on_text)(void * user, const char * text, size_t len, float score), void * user);
}

namespace suzu::voice {

namespace {

constexpr size_t kFrame = 512;                          // 32 毫秒
constexpr int frames(double seconds) { return (int)(seconds * 16000 / kFrame + .5); }
constexpr int kLead = frames(.35);                      // 开口前多留的录音
constexpr int kAsk = frames(.25), kCut = frames(.48);   // 停顿多久问一次说没说完，多久断句
constexpr int kGiveUp = frames(1.5);                    // 没说完但停了这么久，也断句
constexpr int kLong = frames(12), kLongest = frames(18);   // 一句太长时遇到停顿就断，再长就直接断
constexpr int kNoise = frames(.1);                      // 比这短的声音不算说话
constexpr int kTail = frames(.6);                       // 话刚说完就停止录音时，补静音到这么久：听到停顿才会写出最后一个字
constexpr uint32_t kBeam = 16, kPartialBeam = 4;
constexpr int kOnset = frames(.3);                      // 刚开口时还听不出字
constexpr size_t kRefresh = 16000 * 32 / 100;            // 边听边识别的最短间隔
constexpr double kLoad = 2;                             // 间隔至少是上次用时的几倍，长句、慢手机上更新得稀一些

SuzuAsr * asr(void * p) { return static_cast<SuzuAsr *>(p); }

// 去掉单独成段的“嗯”“呃”。整句只有它时保留
std::string drop_fillers(const std::string & text) {
    auto pause = [](char32_t c) { return std::u32string(U"，。、？！…").find(c) != std::u32string::npos; };
    const std::u32string s = decode(text);
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        size_t j = i;
        while (j < s.size() && (s[j] == U'嗯' || s[j] == U'呃' || s[j] == U'额')) j++;
        if (j == i || !(i == 0 || pause(s[i - 1])) || !(j == s.size() || pause(s[j]))) {
            o += s[i++];
            continue;
        }
        const bool last = j + 1 >= s.size();
        if (last && !o.empty() && j < s.size()) o.back() = s[j];   // 句末的标点留给前一段
        i = j + 1;
    }
    return o.empty() ? text : encode(o);
}

}  // namespace

std::unique_ptr<Recognizer> Recognizer::load(const std::string & asr_path, const std::string & vad_path, int n_threads,
                                             std::unique_ptr<Corrector> corrector, std::string * err) {
    std::unique_ptr<Recognizer> r(new Recognizer());
    r->asr_ = suzu_asr_load(asr_path.c_str(), vad_path.c_str(), (uint32_t)n_threads);
    if (!r->asr_) {
        if (err) *err = "cannot load speech model";
        return nullptr;
    }
    r->corrector_ = std::move(corrector);
    return r;
}

Recognizer::~Recognizer() { suzu_asr_free(asr(asr_)); }

void Recognizer::reset() {
    suzu_asr_reset(asr(asr_));
    rest_.clear();
    turn_.clear();
    previous_.clear();
    spoke_ = done_ = false;
    voiced_ = quiet_ = 0;
    tried_ = wait_ = 0;
    shown_.clear();
}

Corrector::Hypotheses Recognizer::hear(const std::vector<float> & audio, unsigned beam) const {
    Corrector::Hypotheses h;
    suzu_asr_recognize(asr(asr_), audio.data(), audio.size(), beam, [](void * user, const char * text, size_t len, float score) {
        static_cast<Corrector::Hypotheses *>(user)->push_back({std::string(text, len), score});
    }, &h);
    return h;
}

std::string Recognizer::partial() {
    if (!spoke_ || voiced_ < kOnset || turn_.size() < tried_ + std::max(kRefresh, wait_)) return {};
    if (tried_ && quiet_ > kAsk) return {};   // 停顿里没有新的字
    const auto start = std::chrono::steady_clock::now();
    const auto h = hear(turn_, kPartialBeam);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    tried_ = turn_.size();
    wait_ = (size_t)(seconds * kLoad * 16000);
    if (h.empty() || h[0].first.empty()) return {};
    std::u32string s = decode(drop_fillers(h[0].first));
    while (!s.empty() && (s.back() == U'。' || s.back() == U'，')) s.pop_back();   // 还没说完
    std::string text = encode(s);
    if (text.empty() || text == shown_) return {};
    return shown_ = text;
}

std::string Recognizer::feed(const int16_t * pcm, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; i++) rest_.push_back(pcm[i] / 32768.f);
    size_t p = 0;
    for (; p + kFrame <= rest_.size(); p += kFrame) step(rest_.data() + p, &out);
    rest_.erase(rest_.begin(), rest_.begin() + (ptrdiff_t)p);
    return out;
}

void Recognizer::step(const float * frame, std::string * out) {
    const bool speaking = suzu_asr_speaking(asr(asr_), frame);
    turn_.insert(turn_.end(), frame, frame + kFrame);
    if (speaking) {
        spoke_ = true;
        done_ = false;
        quiet_ = 0;
        voiced_++;
    } else if (!spoke_) {
        const size_t keep = (size_t)kLead * kFrame;
        if (turn_.size() > keep) turn_.erase(turn_.begin(), turn_.end() - (ptrdiff_t)keep);
        return;
    } else {
        quiet_++;
    }
    const int length = (int)(turn_.size() / kFrame);
    if (quiet_ == kAsk && length > kLong) done_ = true;
    if (!done_ && (quiet_ == kAsk || quiet_ == kCut)) {
        done_ = suzu_asr_finished(asr(asr_), turn_.data(), turn_.size()) > .5f;
    }
    if ((quiet_ >= kCut && done_) || quiet_ >= kGiveUp || length >= kLongest) *out += recognize(!done_);
}

std::string Recognizer::finish() {
    std::string out = spoke_ ? recognize(false) : std::string();
    reset();
    return out;
}

std::string Recognizer::recognize(bool more_to_come) {
    std::vector<float> audio;
    audio.swap(turn_);
    const int voiced = voiced_, quiet = quiet_;
    spoke_ = done_ = false;
    voiced_ = quiet_ = 0;
    tried_ = wait_ = 0;
    shown_.clear();
    if (voiced < kNoise) return {};
    if (quiet < kCut) audio.resize(audio.size() + (size_t)(kTail - quiet) * kFrame);
    const auto h = hear(audio, kBeam);
    if (h.empty() || h[0].first.empty()) return {};
    std::string text = h[0].first;
    if (corrector_) {
        std::u32string heard;
        text = corrector_->correct(h, previous_, &heard);
        previous_ = std::move(heard);
    }
    text = drop_fillers(text);
    // 话没说完就断开的，句号改成逗号，后面接着说
    static const std::string kStop = "。", kComma = "，";
    if (more_to_come && text.size() > kStop.size() && text.compare(text.size() - kStop.size(), kStop.size(), kStop) == 0) {
        text.replace(text.size() - kStop.size(), kStop.size(), kComma);
    }
    return text;
}

}  // namespace suzu::voice
