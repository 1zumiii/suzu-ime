// 语音服务的 JNI 入口：libsuzu_voice_jni.so，由 com.osfans.trime.suzu.voice.VoiceService 在独立进程里的工作线程调用
#include <android/log.h>
#include <jni.h>

#include <chrono>
#include <string>
#include <vector>

#include "voice/recognizer.h"
#include "voice/text.h"

namespace {

using suzu::voice::Recognizer;

std::string path(JNIEnv * env, jstring s) {   // 路径只有 ASCII 字符，改良 UTF-8 与 UTF-8 相同
    if (!s) return {};
    const char * c = env->GetStringUTFChars(s, nullptr);
    std::string o = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return o;
}

jstring text(JNIEnv * env, const std::string & utf8) {
    if (utf8.empty()) return nullptr;
    std::u16string o;
    for (char32_t c : suzu::voice::decode(utf8)) {
        if (c < 0x10000) {
            o += (char16_t)c;
        } else {
            o += (char16_t)(0xD800 + ((c - 0x10000) >> 10));
            o += (char16_t)(0xDC00 + ((c - 0x10000) & 0x3FF));
        }
    }
    return env->NewString(reinterpret_cast<const jchar *>(o.data()), (jsize)o.size());
}

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

// 返回 0 表示语音模型读不了。纠错用的模型或词典有问题时只识别，不纠错
extern "C" JNIEXPORT jlong JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativeLoad(
    JNIEnv * env, jclass, jstring asr, jstring vad, jstring model, jstring vocab, jobjectArray dictionaries, jstring cache,
    jint threads) {
    const double t0 = now_ms();
    suzu::voice::CorrectorOptions opt;
    opt.model_path = path(env, model);
    opt.vocab_path = path(env, vocab);
    opt.dictionary_cache = path(env, cache);
    opt.n_threads = threads;
    for (jsize i = 0, n = env->GetArrayLength(dictionaries); i < n; i++) {
        auto s = static_cast<jstring>(env->GetObjectArrayElement(dictionaries, i));
        opt.dictionaries.push_back(path(env, s));
        env->DeleteLocalRef(s);
    }
    std::string err;
    auto corrector = suzu::voice::Corrector::load(opt, &err);
    if (!corrector) __android_log_print(ANDROID_LOG_WARN, "suzu_voice", "correction off: %s", err.c_str());
    auto r = Recognizer::load(path(env, asr), path(env, vad), threads, std::move(corrector), &err);
    __android_log_print(ANDROID_LOG_INFO, "suzu_voice", "load %s %.0f ms", r ? "ok" : err.c_str(), now_ms() - t0);
    return reinterpret_cast<jlong>(r.release());
}

extern "C" JNIEXPORT jstring JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativeFeed(JNIEnv * env, jclass, jlong handle,
                                                                                              jshortArray pcm) {
    const jsize n = env->GetArrayLength(pcm);
    std::vector<int16_t> x((size_t)n);
    env->GetShortArrayRegion(pcm, 0, n, x.data());
    return text(env, reinterpret_cast<Recognizer *>(handle)->feed(x.data(), x.size()));
}

extern "C" JNIEXPORT jstring JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativePartial(JNIEnv * env, jclass, jlong handle) {
    return text(env, reinterpret_cast<Recognizer *>(handle)->partial());
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativePending(JNIEnv *, jclass, jlong handle) {
    return reinterpret_cast<Recognizer *>(handle)->pending();
}

extern "C" JNIEXPORT jstring JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativeFinish(JNIEnv * env, jclass, jlong handle) {
    return text(env, reinterpret_cast<Recognizer *>(handle)->finish());
}

extern "C" JNIEXPORT void JNICALL Java_com_osfans_trime_suzu_voice_VoiceService_nativeReset(JNIEnv *, jclass, jlong handle) {
    reinterpret_cast<Recognizer *>(handle)->reset();
}
