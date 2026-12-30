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
#include "jni-utils.h"
#include "settings/settings.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/packet_stream.h"
#include "sync/service.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"

namespace sy = suzu::input::sync;
namespace st = suzu::input::settings;

namespace {

JavaVM* g_vm = nullptr;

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
    ScopedEnv e(g_vm);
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

  bool peer_snapshot(const std::string& peer_id, std::string* out) override {
    *out = sy::read_peer_snapshot(user_dir_, peer_id, kDbName);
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
      return changed;  // 状态表没写成时词表也可能已经换了，照样要刷新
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
    ScopedEnv e(g_vm);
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
    ScopedEnv e(g_vm);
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

// 一条蓝牙连接在 Java 侧的收发口（SyncNative.LinkPort）
class JavaPort {
 public:
  JavaPort(JNIEnv* env, jobject port) : port_(env->NewGlobalRef(port)) {
    jclass c = env->GetObjectClass(port);
    send_ = env->GetMethodID(c, "send", "([B)I");
    closed_ = env->GetMethodID(c, "closed", "(I)V");
    env->DeleteLocalRef(c);
  }
  ~JavaPort() {
    ScopedEnv e(g_vm);
    if (e.get()) e.get()->DeleteGlobalRef(port_);
  }
  JavaPort(const JavaPort&) = delete;
  JavaPort& operator=(const JavaPort&) = delete;

  bool ok() const { return port_ && send_ && closed_; }

  // 只在这条连接自己的发送线程上调用，每个包一次，所以线程结束前一直连着虚拟机
  int send(const uint8_t* data, size_t n) {
    thread_local ScopedEnv e(g_vm);
    JNIEnv* env = e.get();
    if (!env) return -1;
    jbyteArray a = env->NewByteArray(static_cast<jsize>(n));
    if (!a) {
      env->ExceptionClear();
      return -1;
    }
    env->SetByteArrayRegion(a, 0, static_cast<jsize>(n), reinterpret_cast<const jbyte*>(data));
    int r = env->CallIntMethod(port_, send_, a);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      r = -1;
    }
    env->DeleteLocalRef(a);
    return r;
  }

  void closed(int reason) {
    ScopedEnv e(g_vm);
    JNIEnv* env = e.get();
    if (!env) return;
    env->CallVoidMethod(port_, closed_, static_cast<jint>(reason));
    if (env->ExceptionCheck()) env->ExceptionClear();
  }

 private:
  jobject port_;
  jmethodID send_ = nullptr;
  jmethodID closed_ = nullptr;
};

using LinkRef = std::shared_ptr<sy::PacketStream>;
LinkRef& L(jlong h) { return *reinterpret_cast<LinkRef*>(h); }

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

SYNC_JNI(jbyteArray, nativeIdentity)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, h ? H(h)->service->identity_json() : "{}");
}

SYNC_JNI(jbyteArray, nativePeers)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, h ? H(h)->service->peers_json() : "[]");
}

SYNC_JNI(jboolean, nativePair)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jboolean asHost) {
  std::string err;
  return h && H(h)->service->pair_linked(bytes(env, peer), asHost == JNI_TRUE, &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeConfirm)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jboolean accept) {
  return h && H(h)->service->confirm(bytes(env, peer), accept == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeSyncNow)(JNIEnv* env, jobject, jlong h, jbyteArray peer) {
  std::string err;
  return h && H(h)->service->sync_now(bytes(env, peer), &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeSetPeer)(JNIEnv* env, jobject, jlong h, jbyteArray peer, jbyteArray prefs) {
  std::string err;
  return h && H(h)->service->set_peer(bytes(env, peer), bytes(env, prefs), &err) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jboolean, nativeForget)(JNIEnv* env, jobject, jlong h, jbyteArray peer) {
  return h && H(h)->service->forget(bytes(env, peer)) ? JNI_TRUE : JNI_FALSE;
}

SYNC_JNI(jlong, nativeLinkOpen)(JNIEnv* env, jobject, jlong h, jboolean central, jint max_packet, jobject port) {
  if (!h || max_packet < static_cast<jint>(sy::PacketStream::kMinPacket)) return 0;
  try {
    auto p = std::make_shared<JavaPort>(env, port);
    if (!p->ok()) return 0;
    LinkRef s = H(h)->service->open_link(
        central == JNI_TRUE, static_cast<size_t>(max_packet), [p](const uint8_t* d, size_t n) { return p->send(d, n); },
        [p](sy::LinkClose why) { p->closed(static_cast<int>(why)); });
    return s ? reinterpret_cast<jlong>(new LinkRef(std::move(s))) : 0;
  } catch (...) {
    return 0;
  }
}

SYNC_JNI(void, nativeLinkStart)(JNIEnv*, jobject, jlong l) {
  if (l) L(l)->start();
}

SYNC_JNI(void, nativeLinkPacket)(JNIEnv* env, jobject, jlong l, jbyteArray data) {
  if (!l) return;
  const std::string p = bytes(env, data);
  if (!p.empty()) L(l)->on_packet(reinterpret_cast<const uint8_t*>(p.data()), p.size());
}

SYNC_JNI(void, nativeLinkReady)(JNIEnv*, jobject, jlong l) {
  if (l) L(l)->on_ready();
}

SYNC_JNI(void, nativeLinkClose)(JNIEnv*, jobject, jlong l, jboolean down) {
  if (l) L(l)->close(down == JNI_TRUE ? sy::LinkClose::Down : sy::LinkClose::Cancelled);
}

SYNC_JNI(void, nativeLinkFree)(JNIEnv*, jobject, jlong l) { delete reinterpret_cast<LinkRef*>(l); }
