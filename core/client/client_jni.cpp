// 客户端库的 JNI 导出（改版 Trime 的 SuzuAppContext、SuzuFix、AppAiConnection）。不依赖 Lua，状态在 client_core 里。
#include <jni.h>

#include <string>
#include <vector>

#include "client/client_core.h"

namespace {

using namespace suzu::client;

std::string bytes_of(JNIEnv * env, jbyteArray a) {
    std::string t;
    if (!a) return t;
    jsize n = env->GetArrayLength(a);
    t.resize((size_t)n);
    if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte *>(&t[0]));
    return t;
}

jbyteArray to_bytes(JNIEnv * env, const std::string & s) {
    jbyteArray a = env->NewByteArray((jsize)s.size());
    if (a && !s.empty()) env->SetByteArrayRegion(a, 0, (jsize)s.size(), reinterpret_cast<const jbyte *>(s.data()));
    return a;
}

jobjectArray to_byte_arrays(JNIEnv * env, const std::vector<std::string> & v) {
    jclass bc = env->FindClass("[B");
    jobjectArray out = env->NewObjectArray((jsize)v.size(), bc, nullptr);
    for (size_t i = 0; i < v.size(); i++) {
        jbyteArray b = to_bytes(env, v[i]);
        env->SetObjectArrayElement(out, (jsize)i, b);
        env->DeleteLocalRef(b);
    }
    return out;
}

}  // namespace

namespace suzu::client {
void jni_link_anchor() {}
}  // namespace suzu::client

// 应用自己的推理服务的看门狗（com.osfans.trime.suzu.ai.AppAiConnection）：连续超时的次数
extern "C" JNIEXPORT jint JNICALL Java_com_osfans_trime_suzu_ai_AppAiConnection_nativeTimeoutStreak(JNIEnv * env, jclass, jstring token) {
    const char * value = env->GetStringUTFChars(token, nullptr);
    if (!value) return 0;
    std::string t = value;
    env->ReleaseStringUTFChars(token, value);
    return (jint)timeout_streak(t);
}

// Trime 的 com.osfans.trime.suzu.SuzuAppContext.nativeSet(ByteArray)：参数是 UTF-8 字节
extern "C" JNIEXPORT void JNICALL Java_com_osfans_trime_suzu_SuzuAppContext_nativeSet(JNIEnv * env, jclass, jbyteArray utf8) {
    set_app_context(bytes_of(env, utf8));
}

// SuzuFix.nativeTake(所选词 UTF-8)：登记的词与之相同时返回 [类别, 候选…]（UTF-8 字节数组的数组；类别 "1" 为选了
// AI 改过的首位，"0" 为其他）并清空，否则返回 null
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeTake(JNIEnv * env, jclass, jbyteArray word) {
    std::vector<std::string> cands;
    if (!fix_take(bytes_of(env, word), &cands)) return nullptr;
    return to_byte_arrays(env, cands);
}

// SuzuFix.nativeScore(上文, 候选[], 时限毫秒)：各候选在上文之后的分数（各字对数概率之和），与输入同序；
// 不打分（上文不足、守护进程不在、超时、AI 关）时返回 null
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeScore(JNIEnv * env, jclass, jbyteArray ctx,
                                                                                            jobjectArray cands, jint budget) {
    std::string c = bytes_of(env, ctx);
    jsize n = cands ? env->GetArrayLength(cands) : 0;
    std::vector<std::string> cs;
    for (jsize i = 0; i < n; i++) {
        auto b = (jbyteArray)env->GetObjectArrayElement(cands, i);
        cs.push_back(bytes_of(env, b));
        env->DeleteLocalRef(b);
    }
    auto v = fix_score(c, cs, budget);
    if (!v) return nullptr;
    jdoubleArray out = env->NewDoubleArray((jsize)v->size());
    if (out) env->SetDoubleArrayRegion(out, 0, (jsize)v->size(), v->data());
    return out;
}

// SuzuPredict.nativePredict(上文, 个数, 时限毫秒)：联想推荐的词（UTF-8 字节数组），按排序分降序；不推荐时返回 null
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_osfans_trime_suzu_SuzuPredict_nativePredict(JNIEnv * env, jclass, jbyteArray ctx,
                                                                                                  jint k, jint budget) {
    auto v = predict(bytes_of(env, ctx), k, budget);
    if (!v) return nullptr;
    std::vector<std::string> words;
    for (auto & [w, s] : *v) words.push_back(w);
    return to_byte_arrays(env, words);
}

// SuzuFix.nativeLookupPut(文字 UTF-8, 光标位置)：放入一条词库查询，返回编号（之前没取走的请求作废）
extern "C" JNIEXPORT jlong JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeLookupPut(JNIEnv * env, jclass, jbyteArray text,
                                                                                          jint cursor) {
    return (jlong)lookup_request(bytes_of(env, text), cursor);
}

// SuzuFix.nativeLookupWait(编号, 时限毫秒)：等输入法线程写回。返回 [起点, 终点, 原词, 同音词…]（UTF-8 字节数组的数组），
// 没找到时返回空数组，超时或编号已过时返回 null
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeLookupWait(JNIEnv * env, jclass, jlong id,
                                                                                                  jint timeoutMs) {
    std::vector<std::string> res;
    if (!lookup_wait(id, timeoutMs, &res)) return nullptr;
    return to_byte_arrays(env, res);
}
