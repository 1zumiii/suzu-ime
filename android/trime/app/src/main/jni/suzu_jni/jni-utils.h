/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <jni.h>

#include <cstdint>
#include <string>
#include <vector>

// 字符串一律走 UTF-16（GetStringChars、NewString）。JNI 的 UTF 接口是 modified UTF-8，
// 处理不了扩展 B 区、emoji 这类四字节字符。空的 jstring 当作空串
inline std::string utf8(JNIEnv* env, jstring s) {
  std::string out;
  if (!s) return out;
  const jsize n = env->GetStringLength(s);
  const jchar* u = env->GetStringChars(s, nullptr);
  if (!u) return out;
  out.reserve(static_cast<size_t>(n) * 3);
  for (jsize i = 0; i < n; i++) {
    uint32_t c = u[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF) {
      c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
      i++;
    } else if (c >= 0xD800 && c <= 0xDFFF) {
      c = 0xFFFD;
    }
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else if (c < 0x800) {
      out += static_cast<char>(0xC0 | (c >> 6));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xE0 | (c >> 12));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (c >> 18));
      out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    }
  }
  env->ReleaseStringChars(s, u);
  return out;
}

inline std::u16string utf16(const std::string& s) {
  std::u16string u;
  u.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const auto b = static_cast<unsigned char>(s[i]);
    uint32_t c = 0xFFFD;
    size_t len = 1;
    if (b < 0x80) {
      c = b;
    } else if ((b >> 5) == 0x6 && i + 1 < s.size()) {
      c = ((b & 0x1F) << 6) | (s[i + 1] & 0x3F);
      len = 2;
    } else if ((b >> 4) == 0xE && i + 2 < s.size()) {
      c = ((b & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
      len = 3;
    } else if ((b >> 3) == 0x1E && i + 3 < s.size()) {
      c = ((b & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
      len = 4;
    }
    i += len;
    if (c >= 0x10000) {
      c -= 0x10000;
      u += static_cast<char16_t>(0xD800 + (c >> 10));
      u += static_cast<char16_t>(0xDC00 + (c & 0x3FF));
    } else {
      u += static_cast<char16_t>(c);
    }
  }
  return u;
}

inline jstring jstr(JNIEnv* env, const std::string& s) {
  const std::u16string u = utf16(s);
  return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

// 局部引用，用完就还。长列表里逐项创建时不会把引用表占满
template <typename T = jobject>
class JRef {
 public:
  JRef(JNIEnv* env, jobject ref) : env_(env), ref_(static_cast<T>(ref)) {}
  JRef(const JRef&) = delete;
  JRef& operator=(const JRef&) = delete;
  ~JRef() {
    if (ref_) env_->DeleteLocalRef(ref_);
  }
  T operator*() const { return ref_; }

 private:
  JNIEnv* env_;
  T ref_;
};

// 在原生线程上回调 Java：没附加到 JVM 的线程临时附加，用完分离（ART 不允许线程带着附加状态退出）
class ScopedEnv {
 public:
  explicit ScopedEnv(JavaVM* vm) : vm_(vm) {
    if (!vm_) return;
    if (vm_->GetEnv(reinterpret_cast<void**>(&env_), JNI_VERSION_1_6) == JNI_EDETACHED) {
      if (vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) attached_ = true;
      else env_ = nullptr;
    }
  }
  ScopedEnv(const ScopedEnv&) = delete;
  ScopedEnv& operator=(const ScopedEnv&) = delete;
  ~ScopedEnv() {
    if (attached_) vm_->DetachCurrentThread();
  }
  JNIEnv* get() const { return env_; }

 private:
  JavaVM* vm_;
  JNIEnv* env_ = nullptr;
  bool attached_ = false;
};
