// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

// 用户导入词库（ime-151）、组合推理与排序设置：安卓接三端共用的核心 input-core/src/dicts、input-core/src/settings。
// 这里只做 jstring 与 UTF-8 std::string 的转换，然后调核心，原样返回结果，不保存状态。

#include <jni.h>

#include <string>
#include <utility>
#include <vector>

#include "dicts/user_dicts.h"
#include "jni-utils.h"
#include "session/code_schemes.h"
#include "settings/pleroma.h"
#include "settings/settings.h"
#include "util/json_lite.h"

namespace dicts = suzu::input::dicts;
namespace pleroma = suzu::input::pleroma;
namespace settings = suzu::input::settings;

namespace {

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

DICTS_JNI(jboolean, hasPending)(JNIEnv* env, jclass, jstring user) {
  dicts::Pending p;
  return dicts::read_pending(utf8(env, user), &p);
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

SETTINGS_JNI(jobjectArray, nativeDescribe)(JNIEnv* env, jclass, jstring user, jstring shared) {
  return guarded(env, [&](std::string* out) {
    settings::DeviceAvailability av;
    av.code_schemes = suzu::session::list_code_schemes(utf8(env, user), utf8(env, shared));
    *out = settings::describe_json(av, settings::kAndroid);
    return SUZU_OK;
  });
}

// 形码方案的键帽字根：[{"key":"a","main":[代表字根],"more":[其余字根]}]
SETTINGS_JNI(jobjectArray, nativeCodeKeys)(JNIEnv* env, jclass, jstring user, jstring shared, jstring scheme) {
  return guarded(env, [&](std::string* out) {
    const auto list = [](const std::vector<std::string>& roots) {
      std::string s;
      for (const auto& r : roots) s += (s.empty() ? "" : ",") + suzu::input::json::quote(r);
      return "[" + s + "]";
    };
    for (const auto& k : suzu::session::load_code_keys(utf8(env, scheme), utf8(env, user), utf8(env, shared))) {
      *out += (out->empty() ? "{\"key\":" : ",{\"key\":") + suzu::input::json::quote(std::string(1, k.key)) + ",\"main\":" + list(k.main) +
              ",\"more\":" + list(k.more) + "}";
    }
    *out = "[" + *out + "]";
    return SUZU_OK;
  });
}

SETTINGS_JNI(jobjectArray, nativeRead)(JNIEnv* env, jclass, jstring user) {
  return guarded(env, [&](std::string* out) { return settings::read_json(utf8(env, user), out, settings::kAndroid); });
}

// 覆盖值里还没有中英混输模式时写一次：新老用户都写“关闭”（手机上不方便按 Shift，设置页也没有这一项）。返回是否写了文件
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
