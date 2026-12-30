// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SyncNative 的句柄，供蓝牙同步（suzu_sync_jni.cc）与离线同步（suzu_offline_sync_jni.cc）共用。
#pragma once

#include <jni.h>

#include <functional>
#include <memory>
#include <string>

#include "sync/folder_sync.h"
#include "sync/service.h"

struct SyncHandle {
  std::string user_dir, name;
  std::function<void(const std::string&, const std::string&)> emit;
  std::shared_ptr<suzu::input::sync::SessionGate> gate;  // 两种同步同一时间只有一个合并词库
  std::unique_ptr<suzu::input::sync::Host> host;
  std::unique_ptr<suzu::input::sync::Service> service;
  std::unique_ptr<suzu::input::sync::FolderHost> folder_host;
  std::unique_ptr<suzu::input::sync::FolderSync> folder;  // nativeOfflineOpen 之后才有
};

inline SyncHandle* H(jlong h) { return reinterpret_cast<SyncHandle*>(h); }

inline std::string bytes(JNIEnv* env, jbyteArray a) {
  if (!a) return {};
  const jsize n = env->GetArrayLength(a);
  std::string s(static_cast<size_t>(n), '\0');
  if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(&s[0]));
  return s;
}

inline jbyteArray to_bytes(JNIEnv* env, const std::string& s) {
  jbyteArray a = env->NewByteArray(static_cast<jsize>(s.size()));
  if (a && !s.empty()) env->SetByteArrayRegion(a, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
  return a;
}
