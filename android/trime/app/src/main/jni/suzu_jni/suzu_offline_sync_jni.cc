// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 离线同步（ime-303）在 Android 上的接口，见 input-core/src/sync/folder_sync.h。词频直接与正在运行的引擎交换。
// 返回值与 FolderSync::Status 的顺序一致，字符串按 UTF-8 字节数组传。
#include <jni.h>

#include <memory>
#include <string>
#include <utility>

#include "addons/cold_word_drop.h"
#include "engine_host.h"
#include "sync/space_code.h"
#include "sync/store.h"
#include "sync_handle.h"
#include "util/json_lite.h"

namespace sy = suzu::input::sync;
namespace json = suzu::input::json;

namespace {

using Status = sy::FolderSync::Status;

class AndroidFolderHost final : public sy::FolderHost {
 public:
  explicit AndroidFolderHost(std::string user_dir) : user_dir_(std::move(user_dir)) {}

  bool exchange_words(const std::string* remote, std::string* before, std::string* after, uint64_t* tick, std::string* err) override {
    const auto h = engine_host();
    const SuzuStatus s = h ? h->exchange_words(remote, before, after, tick) : SUZU_E_NOT_READY;
    if (s == SUZU_OK) return true;
    *err = s == SUZU_E_NOT_READY ? "输入法还没有准备好" : s == SUZU_E_VALIDATION ? "对方的词频格式错误" : "读写不了本机的词频";
    return false;
  }

  void with_cold_file(const std::function<bool()>& write) override { suzu::addons::update_cold_word_file(user_dir_, write); }

 private:
  std::string user_dir_;
};

sy::FolderSync* F(jlong h) { return h ? H(h)->folder.get() : nullptr; }

template <class Fn>
jint run(jlong h, Fn&& fn) {
  sy::FolderSync* f = F(h);
  if (!f) return static_cast<jint>(Status::NotJoined);
  try {
    return static_cast<jint>(fn(*f));
  } catch (...) {
    return static_cast<jint>(Status::Failed);
  }
}

}  // namespace

#define SYNC_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_sync_SyncNative_##name

// private_dir 在 noBackupFilesDir 下：同步码和槽位记录不进系统备份，也不随换机迁移
SYNC_JNI(jboolean, nativeOfflineOpen)(JNIEnv* env, jobject, jlong h, jbyteArray private_dir) {
  const std::string dir = bytes(env, private_dir);
  if (!h || dir.empty()) return JNI_FALSE;
  if (H(h)->folder) return JNI_TRUE;
  try {
    SyncHandle& s = *H(h);
    sy::KeyPair id;
    const std::string device = sy::Store(s.user_dir).identity(&id) ? sy::device_id_of(id.pub) : std::string();
    sy::wipe(id.secret.data(), id.secret.size());
    s.folder_host = std::make_unique<AndroidFolderHost>(s.user_dir);
    s.folder = std::make_unique<sy::FolderSync>(s.user_dir, dir, sy::FolderDevice{device, s.name, "android"}, *s.folder_host, s.gate, s.emit);
    return JNI_TRUE;
  } catch (...) {
    return JNI_FALSE;
  }
}

SYNC_JNI(jint, nativeOfflineCreate)(JNIEnv*, jobject, jlong h) {
  return run(h, [](sy::FolderSync& f) { return f.create(); });
}

SYNC_JNI(jint, nativeOfflineJoin)(JNIEnv* env, jobject, jlong h, jbyteArray code) {
  return run(h, [&](sy::FolderSync& f) { return f.join(bytes(env, code)); });
}

SYNC_JNI(jint, nativeOfflineLeave)(JNIEnv*, jobject, jlong h) {
  return run(h, [](sy::FolderSync& f) { return f.leave(); });
}

SYNC_JNI(jbyteArray, nativeOfflineCode)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, F(h) ? sy::display_space_code(F(h)->code()) : "");
}

SYNC_JNI(jbyteArray, nativeOfflineStatus)(JNIEnv* env, jobject, jlong h) {
  return to_bytes(env, F(h) ? F(h)->status_json() : "{}");
}

SYNC_JNI(jint, nativeOfflineSet)(JNIEnv* env, jobject, jlong h, jbyteArray parts) {
  return run(h, [&](sy::FolderSync& f) { return f.set_parts(bytes(env, parts)); });
}

// 返回计划的 JSON，没能开始时为空
SYNC_JNI(jbyteArray, nativeOfflineBegin)(JNIEnv* env, jobject, jlong h, jbyteArray task_json) {
  sy::Task task;
  sy::Plan plan;
  if (!sy::from_json(bytes(env, task_json), &task) ||
      run(h, [&](sy::FolderSync& f) { return f.begin(task, &plan); }) != static_cast<jint>(Status::Ok)) return to_bytes(env, "");
  return to_bytes(env, sy::to_json(plan));
}

// 立即返回，结果见事件 offline_step
SYNC_JNI(jint, nativeOfflineAdvance)(JNIEnv* env, jobject, jlong h, jlong run_id, jbyteArray report_json) {
  sy::Report report;
  if (!sy::from_json(bytes(env, report_json), &report)) return static_cast<jint>(Status::Invalid);
  return run(h, [&](sy::FolderSync& f) { return f.start_advance(static_cast<uint64_t>(run_id), report); });
}

SYNC_JNI(void, nativeOfflineEnd)(JNIEnv* env, jobject, jlong h, jlong run_id, jbyteArray error) {
  if (F(h)) F(h)->end(static_cast<uint64_t>(run_id), bytes(env, error));
}

// 加入信息，不含密码。没有开启，或地址里夹着账号密码时为空
SYNC_JNI(jbyteArray, nativeOfflineInvite)(JNIEnv* env, jobject, jlong h, jbyteArray service, jbyteArray address, jbyteArray account) {
  if (!F(h)) return to_bytes(env, "");
  return to_bytes(env, sy::encode_invite({bytes(env, service), bytes(env, address), bytes(env, account), F(h)->code()}));
}

// {"service","address","account","code"}。也认单独的同步码，这时前三项为空。都不是时返回空
SYNC_JNI(jbyteArray, nativeOfflineParseInvite)(JNIEnv* env, jobject, jbyteArray text) {
  sy::Invite v;
  const std::string s = bytes(env, text);
  if (!sy::parse_invite(s, &v) && !sy::normalize_space_code(s, &v.code)) return to_bytes(env, "");
  return to_bytes(env, "{\"service\":" + json::quote(v.service) + ",\"address\":" + json::quote(v.address) + ",\"account\":" +
                           json::quote(v.account) + ",\"code\":" + json::quote(sy::display_space_code(v.code)) + "}");
}
