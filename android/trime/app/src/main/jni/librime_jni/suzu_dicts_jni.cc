// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

// 用户导入词库（ime-151）、组合推理与排序设置：安卓接三端共用的核心 input-core/src/dicts、input-core/src/settings。
// 这里只做 jstring 与 UTF-8 std::string 的转换，然后调核心，原样返回结果，不保存状态。
// 转换走 UTF-16（GetStringChars/NewString），不用 modified UTF-8：后者处理不了扩展 B 区等四字节字符。

#include <jni.h>
#include <rime_api.h>

#include <string>
#include <utility>
#include <vector>

#include "dicts/deploy.h"
#include "dicts/user_dicts.h"
#include "settings/pleroma.h"
#include "settings/settings.h"

namespace dicts = suzu::input::dicts;
namespace pleroma = suzu::input::pleroma;
namespace settings = suzu::input::settings;

namespace {

std::string utf8(JNIEnv* env, jstring s) {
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

jstring jstr(JNIEnv* env, const std::string& s) {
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
  return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

// 核心的 (状态码, JSON) 原样交给 Kotlin：第 0 项状态码，第 1 项 JSON
jobjectArray pair(JNIEnv* env, SuzuStatus st, const std::string& json) {
  jclass cls = env->FindClass("java/lang/String");
  jobjectArray a = env->NewObjectArray(2, cls, nullptr);
  env->DeleteLocalRef(cls);
  jstring code = jstr(env, std::to_string(static_cast<int>(st)));
  jstring body = jstr(env, json);
  env->SetObjectArrayElement(a, 0, code);
  env->SetObjectArrayElement(a, 1, body);
  env->DeleteLocalRef(code);
  env->DeleteLocalRef(body);
  return a;
}

// 核心函数可能抛出（如内存不足），异常不能穿过 JNI
template <typename F>
jobjectArray guarded(JNIEnv* env, F&& fn) {
  std::string out;
  SuzuStatus st = SUZU_E_INTERNAL;
  try {
    st = fn(&out);
  } catch (...) {
    out.clear();
  }
  return pair(env, st, out);
}

}  // namespace

#define DICTS_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_dict_DictCore_##name

DICTS_JNI(void, setMainDict)(JNIEnv* env, jclass, jstring name) { dicts::set_main_dict(utf8(env, name)); }

// points 依次是 x0, y0, x1, y1, ...
DICTS_JNI(void, setSourceWeightMap)(JNIEnv* env, jclass, jdoubleArray points) {
  std::vector<std::pair<double, double>> map;
  const jsize n = points ? env->GetArrayLength(points) : 0;
  if (n > 0) {
    jdouble* p = env->GetDoubleArrayElements(points, nullptr);
    for (jsize i = 0; i + 1 < n; i += 2) map.emplace_back(p[i], p[i + 1]);
    env->ReleaseDoubleArrayElements(points, p, JNI_ABORT);
  }
  dicts::set_source_weight_map(map);
}

DICTS_JNI(jobjectArray, compose)(JNIEnv* env, jclass, jstring user, jstring shared) {
  return guarded(env, [&](std::string* out) { return dicts::compose(utf8(env, user), utf8(env, shared), out); });
}

DICTS_JNI(jobjectArray, preview)(JNIEnv* env, jclass, jstring user, jstring shared, jstring path) {
  return guarded(env, [&](std::string* out) { return dicts::preview(utf8(env, user), utf8(env, shared), utf8(env, path), out); });
}

DICTS_JNI(jobjectArray, commit)(JNIEnv* env, jclass, jstring user, jstring shared, jstring token, jstring options) {
  return guarded(env, [&](std::string* out) { return dicts::commit(utf8(env, user), utf8(env, shared), utf8(env, token), utf8(env, options), out); });
}

DICTS_JNI(jobjectArray, list)(JNIEnv* env, jclass, jstring user) {
  return guarded(env, [&](std::string* out) { return dicts::list(utf8(env, user), out); });
}

DICTS_JNI(jobjectArray, update)(JNIEnv* env, jclass, jstring user, jstring shared, jstring id, jstring changes) {
  return guarded(env, [&](std::string* out) { return dicts::update(utf8(env, user), utf8(env, shared), utf8(env, id), utf8(env, changes), out); });
}

DICTS_JNI(jobjectArray, entries)(JNIEnv* env, jclass, jstring user, jstring scope, jstring filter, jstring query,
                                jint offset, jint limit) {
  return guarded(env, [&](std::string* out) { return dicts::entries(utf8(env, user), utf8(env, scope), utf8(env, filter), utf8(env, query), offset,
                                 limit, out); });
}

DICTS_JNI(jobjectArray, setReading)(JNIEnv* env, jclass, jstring user, jstring shared, jstring scope, jstring word,
                                   jstring oldReading, jstring newReading) {
  return guarded(env, [&](std::string* out) { return dicts::set_reading(utf8(env, user), utf8(env, shared), utf8(env, scope), utf8(env, word),
                                     utf8(env, oldReading), utf8(env, newReading), out); });
}

DICTS_JNI(void, forgetFailure)(JNIEnv* env, jclass, jstring user) { dicts::forget_failure(utf8(env, user)); }

DICTS_JNI(jboolean, prepare)(JNIEnv* env, jclass, jstring user) { return dicts::prepare(utf8(env, user)); }

DICTS_JNI(jboolean, hasPending)(JNIEnv* env, jclass, jstring user) {
  dicts::Pending p;
  return dicts::read_pending(utf8(env, user), &p);
}

// 返回 dicts::VerifyResult 的名字：none、committed、rolled_back、failed
DICTS_JNI(jstring, verifyAfterDeploy)(JNIEnv* env, jclass, jstring user, jstring schema) {
  return jstr(env, dicts::verify_result_name(
                       dicts::verify_after_deploy(rime_get_api(), utf8(env, user), utf8(env, schema))));
}

// ------------------------------------------------------------------ 组合推理（Pleroma）：只转发到核心，原样返回
#define PLEROMA_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_ai_PleromaCore_##name

PLEROMA_JNI(jobjectArray, library)(JNIEnv* env, jclass, jstring user, jstring catalog, jstring models) {
  return guarded(env, [&](std::string* out) {
    return pleroma::library_json(utf8(env, user), utf8(env, catalog), utf8(env, models), out);
  });
}

PLEROMA_JNI(jobjectArray, read)(JNIEnv* env, jclass, jstring user, jstring catalog, jstring models) {
  return guarded(env, [&](std::string* out) {
    return pleroma::read_json(utf8(env, user), utf8(env, catalog), utf8(env, models), out);
  });
}

PLEROMA_JNI(jobjectArray, write)(JNIEnv* env, jclass, jstring user, jstring catalog, jstring models, jstring changes) {
  return guarded(env, [&](std::string* out) {
    return pleroma::write_json(utf8(env, user), utf8(env, catalog), utf8(env, models), utf8(env, changes), out);
  });
}

PLEROMA_JNI(jobjectArray, remove)(JNIEnv* env, jclass, jstring user, jstring catalog, jstring models, jstring id) {
  return guarded(env, [&](std::string* out) {
    return pleroma::remove_json(utf8(env, user), utf8(env, catalog), utf8(env, models), utf8(env, id), out);
  });
}

PLEROMA_JNI(jboolean, references)(JNIEnv* env, jclass, jstring user, jstring path) {
  try {
    return pleroma::references(utf8(env, user), utf8(env, path));
  } catch (...) {
    return true;
  }
}

// ------------------------------------------------------------------ 排序与输入设置：字段表、校验和模糊音联动规则与桌面端共用核心，
// 只是覆盖值写 suzu_rank.yaml、生效值取 build/suzu.schema.yaml（settings::kAndroid）
#define SETTINGS_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_suzu_settings_SettingsCore_##name

SETTINGS_JNI(jobjectArray, nativeDescribe)(JNIEnv* env, jclass) {
  return guarded(env, [&](std::string* out) {
    *out = settings::describe_json({}, settings::kAndroid);
    return SUZU_OK;
  });
}

SETTINGS_JNI(jobjectArray, nativeRead)(JNIEnv* env, jclass, jstring user) {
  return guarded(env, [&](std::string* out) { return settings::read_json(utf8(env, user), out, settings::kAndroid); });
}

// 覆盖值里还没有中英混输模式时写一次：升级前就在用的写“大小写”，新装写“关闭”（手机上不方便按 Shift）。返回是否写了文件
SETTINGS_JNI(jboolean, nativeInitMixedMode)(JNIEnv* env, jclass, jstring user) {
  try {
    return settings::init_mixed_mode(utf8(env, user), settings::kAndroid) ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

// 校验失败时第 1 项是 {"键": "原因"}
SETTINGS_JNI(jobjectArray, nativeWrite)(JNIEnv* env, jclass, jstring user, jstring changes) {
  return guarded(env, [&](std::string* out) {
    return settings::write_json(utf8(env, user), utf8(env, changes), out, settings::kAndroid);
  });
}
