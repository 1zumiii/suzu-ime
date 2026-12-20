// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 设备同步（ime-201）：共享核心的同步服务（input-core/src/sync）在 Android 上的接口。
// 词典合并要在 Rime 线程上做，由 Kotlin 的 SyncNative.syncUserData() 完成（等 Rime 的同步结束才返回）；
// 读写快照文件和设置文件在这里做。字符串一律按 UTF-8 字节数组传，设备名里的 emoji 不会变形。
#include <jni.h>

#include <memory>
#include <string>
#include <vector>

#include "addons/cold_word_drop.h"
#include "settings/settings.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/service.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"

namespace sy = suzu::input::sync;
namespace st = suzu::input::settings;

namespace {

JavaVM* g_vm = nullptr;

// 在同步服务的工作线程上回调 Java：没附加到 JVM 的线程临时附加，用完分离（ART 不允许线程带着附加状态退出）
class ScopedEnv {
 public:
  ScopedEnv() {
    if (!g_vm) return;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env_), JNI_VERSION_1_6) == JNI_EDETACHED) {
      if (g_vm->AttachCurrentThread(&env_, nullptr) == JNI_OK) attached_ = true;
      else env_ = nullptr;
    }
  }
  ~ScopedEnv() {
    if (attached_) g_vm->DetachCurrentThread();
  }
  JNIEnv* get() const { return env_; }

 private:
  JNIEnv* env_ = nullptr;
  bool attached_ = false;
};

std::string bytes(JNIEnv* env, jbyteArray a) {
  if (!a) return {};
  const jsize n = env->GetArrayLength(a);
  std::string s(static_cast<size_t>(n), '\0');
  if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(&s[0]));
  return s;
}

jbyteArray to_bytes(JNIEnv* env, const std::string& s) {
  jbyteArray a = env->NewByteArray(static_cast<jsize>(s.size()));
  if (a && !s.empty()) env->SetByteArrayRegion(a, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
  return a;
}

// Android 的方案与用户词典都叫 suzu（所有词库包共用 suzu.userdb）
constexpr char kDbName[] = "suzu";

class AndroidHost final : public sy::Host {
 public:
  AndroidHost(JNIEnv* env, jobject callback, std::string user_dir) : user_dir_(std::move(user_dir)) {
    callback_ = env->NewGlobalRef(callback);
    jclass c = env->GetObjectClass(callback);
    sync_ = env->GetMethodID(c, "syncUserData", "()Z");
    event_ = env->GetMethodID(c, "onEvent", "([B[B)V");
    env->DeleteLocalRef(c);
  }
  ~AndroidHost() override {
    ScopedEnv e;
    if (e.get() && callback_) e.get()->DeleteGlobalRef(callback_);
  }

  bool export_userdb(std::string* snapshot, std::string* err) override {
    if (!sync_user_data()) {
      *err = "Rime 同步失败";
      return false;
    }
    const SuzuStatus s = sy::read_own_snapshot(user_dir_, kDbName, snapshot);
    if (s == SUZU_E_NOT_FOUND) {  // 还没打过字，没有用户词典：只收不发
      snapshot->clear();
      return true;
    }
    if (s != SUZU_OK) {
      *err = "读不到本机词典快照";
      return false;
    }
    return true;
  }

  bool import_userdb(const std::string& peer_id, const std::string& snapshot, std::string* err) override {
    if (sy::stage_peer_snapshot(user_dir_, peer_id, kDbName, snapshot, err) != SUZU_OK) return false;
    if (!sync_user_data()) {
      *err = "Rime 合并失败";
      return false;
    }
    return true;
  }

  std::string export_config() override { return st::export_shared(user_dir_, st::kAndroid); }

  bool import_config(const std::string& config, std::string* applied, std::string* err) override {
    std::vector<std::string> keys;
    if (st::import_shared(user_dir_, config, st::kAndroid, &keys) != SUZU_OK) {
      *err = "写不进设置";
      return false;
    }
    std::string o = "[";
    for (size_t i = 0; i < keys.size(); i++) o += (i ? "," : "") + suzu::input::json::quote(keys[i]);
    *applied = o + "]";
    return true;
  }

  bool export_cold(std::string* out, std::string* err) override {
    return sy::export_cold_state(user_dir_, out, err);
  }

  bool import_cold(const std::string& data, std::string* err) override {
    // 与删词、置顶共用文件锁并在写完后刷新进程内共享的小黑屋表：否则还开着的会话删词、置顶时会用旧表覆盖刚合并的文件，
    // 被覆盖掉的规则下次同步又会被当成删除传回别的设备
    bool ok = false;
    suzu::addons::update_cold_word_file(user_dir_, [&] {
      bool changed = false;
      ok = sy::merge_cold_state(user_dir_, data, &changed, err);
      return ok && changed;
    });
    return ok;
  }

  bool export_mapping(std::string* out, std::string* err) override {
    return sy::export_mapping(user_dir_, out, err);
  }

  bool import_mapping(const std::string& data, std::string* err) override {
    return sy::merge_mapping(user_dir_, data, err);
  }

  bool export_recent(std::string* out, std::string* err) override {
    return sy::export_recent_words(user_dir_, out, err);
  }

  bool import_recent(const std::string& data, std::string* err) override {
    bool changed = false;
    return sy::merge_recent_words(user_dir_, data, &changed, err);
  }

  void emit(const std::string& event, const std::string& detail) {
    ScopedEnv e;
    JNIEnv* env = e.get();
    if (!env || !event_) return;
    jbyteArray a = to_bytes(env, event), b = to_bytes(env, detail);
    env->CallVoidMethod(callback_, event_, a, b);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(a);
    env->DeleteLocalRef(b);
  }

 private:
  bool sync_user_data() {
    ScopedEnv e;
    JNIEnv* env = e.get();
    if (!env || !sync_) return false;
    const jboolean ok = env->CallBooleanMethod(callback_, sync_);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      return false;
    }
    return ok == JNI_TRUE;
  }

  std::string user_dir_;
  jobject callback_ = nullptr;
  jmethodID sync_ = nullptr;
  jmethodID event_ = nullptr;
};

struct Handle {
  std::unique_ptr<AndroidHost> host;
  std::unique_ptr<sy::Service> service;
};

Handle* H(jlong h) { return reinterpret_cast<Handle*>(h); }

}  // namespace

#define SYNC_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_sync_SyncNative_##name

SYNC_JNI(jlong, nativeCreate)(JNIEnv* env, jobject self, jbyteArray user, jbyteArray name) {
  try {
    if (!g_vm) env->GetJavaVM(&g_vm);
    auto h = std::make_unique<Handle>();
    const std::string dir = bytes(env, user);
    h->host = std::make_unique<AndroidHost>(env, self, dir);
    AndroidHost* host = h->host.get();
    h->service = std::make_unique<sy::Service>(dir, sy::HelloInfo{bytes(env, name), "android"}, *host,
                                               [host](const std::string& e, const std::string& d) { host->emit(e, d); });
    return reinterpret_cast<jlong>(h.release());
  } catch (...) {
    return 0;
  }
}

SYNC_JNI(void, nativeDestroy)(JNIEnv*, jobject, jlong h) {
  if (!h) return;
  H(h)->service.reset();   // 等进行中的会话结束（工作线程里会回调 Java，这里不能持有别的锁）
  delete H(h);
}

// 返回实际端口，失败为 -1
SYNC_JNI(jint, nativeStart)(JNIEnv*, jobject, jlong h, jint port) {
  if (!h) return -1;
  int p = 0;
  std::string err;
  return H(h)->service->start(port, &p, &err) ? p : -1;
}

SYNC_JNI(jbyteArray, nativeIdentity)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, h ? H(h)->service->identity_json() : "{}");
}

SYNC_JNI(jbyteArray, nativePeers)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, h ? H(h)->service->peers_json() : "[]");
}

SYNC_JNI(jboolean, nativePair)(JNIEnv* env, jobject, jlong h, jbyteArray host, jint port, jboolean asHost) {
  std::string err;
  return h && H(h)->service->pair(bytes(env, host), port, asHost == JNI_TRUE, &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeConfirm)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jboolean accept) {
  return h && H(h)->service->confirm(bytes(env, peer), accept == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeSyncNow)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jbyteArray host, jint port) {
  std::string err;
  return h && H(h)->service->sync_now(bytes(env, peer), bytes(env, host), port, &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeSetPeer)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jbyteArray prefs) {
  std::string err;
  return h && H(h)->service->set_peer(bytes(env, peer), bytes(env, prefs), &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeForget)(JNIEnv* env, jobject, jlong h, jbyteArray peer) {
  return h && H(h)->service->forget(bytes(env, peer)) ? JNI_TRUE : JNI_FALSE;
}
