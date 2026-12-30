// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later
//
// WebDAV 同步的搬运流程（ime-303）在 Android 上的接口，见 RemoteBridge.h。发请求和与核心通信由 Kotlin 的 RemoteNative.Port 实现，
// 都在调用 probe、run 的线程上回调。字符串按 UTF-8 字节数组传。
#include <jni.h>

#include <cstdlib>
#include <string>

#include "RemoteBridge.h"
#include "sync_handle.h"

namespace {

struct Port {
  JNIEnv* env;
  jobject self;
  jmethodID http, cancelled, begin, advance, end;

  Port(JNIEnv* e, jobject port) : env(e), self(port) {
    jclass c = env->GetObjectClass(port);
    http = env->GetMethodID(c, "http", "([B[[BZ[[B[B)[[B");
    cancelled = env->GetMethodID(c, "cancelled", "()Z");
    begin = env->GetMethodID(c, "begin", "([B)[B");
    advance = env->GetMethodID(c, "advance", "(J[B)[B");
    end = env->GetMethodID(c, "end", "(J[B)V");
    env->DeleteLocalRef(c);
  }

  // 回调里抛了异常就当作没有结果，不能带着异常回到 C++
  bool failed() {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
  }
};

// 一次回调里产生的局部引用一起释放
class Frame {
 public:
  explicit Frame(JNIEnv* env) : env_(env), ok_(env->PushLocalFrame(32) == 0) {
    if (!ok_) env_->ExceptionClear();
  }
  ~Frame() {
    if (ok_) env_->PopLocalFrame(nullptr);
  }
  explicit operator bool() const { return ok_; }

 private:
  JNIEnv* env_;
  bool ok_;
};

Port& P(void* context) { return *static_cast<Port*>(context); }

jobjectArray list(JNIEnv* env, const char* const* items, size_t n) {
  jclass c = env->FindClass("[B");
  jobjectArray a = env->NewObjectArray(static_cast<jsize>(n), c, nullptr);
  for (size_t i = 0; a && i < n; i++) {
    jbyteArray s = to_bytes(env, items[i]);
    env->SetObjectArrayElement(a, static_cast<jsize>(i), s);
    env->DeleteLocalRef(s);
  }
  return a;
}

std::string item(JNIEnv* env, jobjectArray a, jsize i) {
  auto s = static_cast<jbyteArray>(env->GetObjectArrayElement(a, i));
  std::string v = bytes(env, s);
  env->DeleteLocalRef(s);
  return v;
}

SuzuRemoteHttp http_of(Port* port) {
  SuzuRemoteHttp h;
  h.context = port;
  h.http = [](void* context, const SuzuRemoteRequest* q, SuzuRemoteResponse* out) {
    Port& p = P(context);
    JNIEnv* env = p.env;
    Frame frame(env);
    suzu_remote_response_set(out, 0, "other", nullptr, 0);
    if (!frame) return;
    // 返回值依次为状态码、错误代号、正文，之后是名称、值交替的响应头
    auto r = static_cast<jobjectArray>(env->CallObjectMethod(
        p.self, p.http, to_bytes(env, q->method), list(env, q->path, q->path_count), static_cast<jboolean>(q->directory),
        list(env, q->headers, 2 * q->header_count), to_bytes(env, std::string(static_cast<const char*>(q->body), q->body_size))));
    if (p.failed() || !r) return;
    const jsize n = env->GetArrayLength(r);
    if (n < 3) return;
    const std::string body = item(env, r, 2);
    suzu_remote_response_set(out, std::atoi(item(env, r, 0).c_str()), item(env, r, 1).c_str(), body.data(), body.size());
    for (jsize i = 3; i + 1 < n; i += 2) suzu_remote_response_header(out, item(env, r, i).c_str(), item(env, r, i + 1).c_str());
  };
  h.cancelled = [](void* context) {
    Port& p = P(context);
    const bool v = p.env->CallBooleanMethod(p.self, p.cancelled);
    return p.failed() || v;
  };
  return h;
}

SuzuRemoteCore core_of(Port* port) {
  SuzuRemoteCore c;
  c.context = port;
  c.begin = [](void* context, const char* task, SuzuRemoteReply* plan) {
    Port& p = P(context);
    Frame frame(p.env);
    if (!frame) return false;
    auto r = static_cast<jbyteArray>(p.env->CallObjectMethod(p.self, p.begin, to_bytes(p.env, task)));
    if (p.failed() || !r) return false;
    suzu_remote_reply(plan, bytes(p.env, r).c_str());
    return true;
  };
  c.advance = [](void* context, uint64_t run, const char* report, SuzuRemoteReply* step) {
    Port& p = P(context);
    Frame frame(p.env);
    if (!frame) return;
    auto r = static_cast<jbyteArray>(p.env->CallObjectMethod(p.self, p.advance, static_cast<jlong>(run), to_bytes(p.env, report)));
    if (!p.failed() && r) suzu_remote_reply(step, bytes(p.env, r).c_str());
  };
  c.end = [](void* context, uint64_t run, const char* error) {
    Port& p = P(context);
    Frame frame(p.env);
    if (!frame) return;
    p.env->CallVoidMethod(p.self, p.end, static_cast<jlong>(run), to_bytes(p.env, error));
    p.failed();
  };
  return c;
}

jbyteArray take(JNIEnv* env, char* s) {
  jbyteArray a = to_bytes(env, s);
  suzu_remote_free(s);
  return a;
}

}  // namespace

#define REMOTE_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_sync_webdav_RemoteNative_##name

REMOTE_JNI(jbyteArray, nativeAdapters)(JNIEnv* env, jobject) { return take(env, suzu_remote_adapters()); }

REMOTE_JNI(jbyteArray, nativeProbe)(JNIEnv* env, jobject, jbyteArray adapter, jbyteArray name, jobject port) {
  Port p(env, port);
  return take(env, suzu_remote_probe(bytes(env, adapter).c_str(), http_of(&p), bytes(env, name).c_str()));
}

REMOTE_JNI(jbyteArray, nativeRun)(JNIEnv* env, jobject, jbyteArray adapter, jbyteArray task, jbyteArray server, jobject port) {
  Port p(env, port);
  return take(env, suzu_remote_run(bytes(env, adapter).c_str(), http_of(&p), core_of(&p), bytes(env, task).c_str(), bytes(env, server).c_str()));
}

REMOTE_JNI(jint, nativeRetry)(JNIEnv* env, jobject, jbyteArray failure, jint retry_after, jint failures) {
  return suzu_remote_retry(bytes(env, failure).c_str(), retry_after, failures);
}
