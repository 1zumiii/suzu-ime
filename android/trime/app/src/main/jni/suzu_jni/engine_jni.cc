// SPDX-FileCopyrightText: 2015 - 2024 Rime community
// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

// 输入引擎的 JNI 入口。引擎、会话与用户词都在 input-core/src/mobile/host.h，这里只转换类型。
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <jni.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "engine_host.h"
#include "jni-utils.h"
#include "logic/formula_variants.h"
#include "mobile/host.h"
#include "session/flat_config.h"

using suzu::input::SnapshotData;
using suzu::input::mobile::Host;
using suzu::input::mobile::Notice;
using Config = std::shared_ptr<const suzu::session::FlatConfig>;

namespace {

JavaVM* g_vm = nullptr;

struct Class {
  jclass cls = nullptr;
  jmethodID init = nullptr;
  void load(JNIEnv* env, const char* name, const char* signature) {
    JRef<jclass> local(env, env->FindClass(name));
    cls = static_cast<jclass>(env->NewGlobalRef(*local));
    init = signature ? env->GetMethodID(cls, "<init>", signature) : nullptr;
  }
};
Class g_object, g_string, g_integer, g_candidate, g_commit, g_composition, g_status, g_response, g_bulk;
jclass g_rime = nullptr;
jmethodID g_handle_message = nullptr;

// 引擎停着时为空，这时各函数返回空结果。调用中的函数自己持有一份，停引擎不会让它用到已释放的内容
std::mutex g_mu;
std::shared_ptr<Host> g_host;

std::shared_ptr<Host> host() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_host;
}

void notify(Notice type, const std::string& value) {
#ifdef __ANDROID__
  if (type == Notice::Deploy && value == "failure")   // “部署失败”通知里的日志按这个标签取
    if (auto h = host()) __android_log_write(ANDROID_LOG_WARN, "rime.trime", h->error().c_str());
#endif
  ScopedEnv scoped(g_vm);
  JNIEnv* env = scoped.get();
  if (!env) return;
  JRef<jobjectArray> args(env, env->NewObjectArray(1, g_object.cls, nullptr));
  JRef<jstring> text(env, jstr(env, value));
  env->SetObjectArrayElement(*args, 0, *text);
  env->CallStaticVoidMethod(g_rime, g_handle_message, static_cast<jint>(type), *args);
  // 通知里出的错不影响引擎：记下日志，接着往下做
  if (env->ExceptionCheck()) {
    env->ExceptionDescribe();
    env->ExceptionClear();
  }
}

jobject commit_object(JNIEnv* env, const std::string& text) {
  JRef<jstring> s(env, text.empty() ? nullptr : jstr(env, text));
  return env->NewObject(g_commit.cls, g_commit.init, *s);
}

jobject composition_object(JNIEnv* env, const SnapshotData& d) {
  const bool shown = d.composing;
  JRef<jstring> preedit(env, shown ? jstr(env, d.preedit) : nullptr);
  JRef<jstring> preview(env, shown && d.commit_preview ? jstr(env, *d.commit_preview) : nullptr);
  const jint length = shown ? env->GetStringLength(*preedit) : 0;
  return env->NewObject(g_composition.cls, g_composition.init, length, shown ? d.preedit_caret : 0,
                        shown ? d.preedit_sel_start : 0, shown ? d.preedit_sel_end : 0, *preedit, *preview);
}

jobject status_object(JNIEnv* env, const SnapshotData& d) {
  JRef<jstring> id(env, jstr(env, d.schema_id));
  JRef<jstring> name(env, jstr(env, d.schema_name));
  // 依次是 isDisabled、isComposing、isAsciiMode、isFullShape、isSimplified、isTraditional、isAsciiPunct
  return env->NewObject(g_status.cls, g_status.init, *id, *name, JNI_FALSE, static_cast<jboolean>(d.composing),
                        static_cast<jboolean>(d.ascii_mode), static_cast<jboolean>(d.full_shape),
                        static_cast<jboolean>(d.simplified), JNI_FALSE, static_cast<jboolean>(d.ascii_punct));
}

jobjectArray candidate_array(JNIEnv* env, const std::vector<std::pair<std::string, std::string>>& list) {
  jobjectArray a = env->NewObjectArray(static_cast<jsize>(list.size()), g_candidate.cls, nullptr);
  JRef<jstring> label(env, jstr(env, ""));
  for (size_t i = 0; a && i < list.size(); i++) {
    JRef<jstring> text(env, jstr(env, list[i].first));
    JRef<jstring> comment(env, jstr(env, list[i].second));
    JRef<> item(env, env->NewObject(g_candidate.cls, g_candidate.init, *text, *comment, *label));
    env->SetObjectArrayElement(a, static_cast<jsize>(i), *item);
  }
  return a;
}

jobjectArray string_array(JNIEnv* env, const std::vector<std::string>& list) {
  jobjectArray a = env->NewObjectArray(static_cast<jsize>(list.size()), g_string.cls, nullptr);
  for (size_t i = 0; a && i < list.size(); i++) {
    JRef<jstring> s(env, jstr(env, list[i]));
    env->SetObjectArrayElement(a, static_cast<jsize>(i), *s);
  }
  return a;
}

}  // namespace

std::shared_ptr<Host> engine_host() { return host(); }

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* /* reserved */) {
  g_vm = vm;
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
#define CORE "com/osfans/trime/core/"
#define STR "Ljava/lang/String;"
  g_object.load(env, "java/lang/Object", nullptr);
  g_string.load(env, "java/lang/String", nullptr);
  g_integer.load(env, "java/lang/Integer", "(I)V");
  g_candidate.load(env, CORE "CandidateProto", "(" STR STR STR ")V");
  g_commit.load(env, CORE "CommitProto", "(" STR ")V");
  g_composition.load(env, CORE "CompositionProto", "(IIII" STR STR ")V");
  g_status.load(env, CORE "StatusProto", "(" STR STR "ZZZZZZZ)V");
  g_response.load(env, CORE "RimeResponse",
                  "(L" CORE "CommitProto;L" CORE "CompositionProto;L" CORE "Candidates;L" CORE "StatusProto;)V");
  g_bulk.load(env, CORE "Candidates$Bulk", "(II[L" CORE "CandidateProto;)V");
  JRef<jclass> rime(env, env->FindClass(CORE "Rime"));
  g_rime = static_cast<jclass>(env->NewGlobalRef(*rime));
  g_handle_message = env->GetStaticMethodID(g_rime, "handleRimeMessage", "(I[Ljava/lang/Object;)V");
#undef STR
#undef CORE
  return JNI_VERSION_1_6;
}

#define RIME_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_core_Rime_##name
#define CONFIG_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_core_RimeConfig_##name
#define USERDICT_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_osfans_trime_data_userdict_UserDictManager_##name

// ---------------------------------------------------------------- 启动、部署、同步

// 分两步：prepare 之后还没有读任何文件，App 在此迁移旧数据、启用词库包，再开始准备
RIME_JNI(void, prepareRime)(JNIEnv* env, jclass, jstring shared_dir, jstring user_dir, jstring version_name) {
  auto h = std::make_shared<Host>(utf8(env, shared_dir), utf8(env, user_dir), utf8(env, version_name), notify);
  std::lock_guard<std::mutex> lk(g_mu);
  g_host.swap(h);
}

RIME_JNI(void, startRimeMaintenance)(JNIEnv*, jclass, jboolean rebuild_index) {
  if (auto h = host()) h->start(rebuild_index == JNI_TRUE);
}

// 返回时后台线程已结束，用户词已写入文件。别的线程上还有没做完的调用时先等它
RIME_JNI(void, exitRime)(JNIEnv*, jclass) {
  std::shared_ptr<Host> h;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    h.swap(g_host);
  }
  if (h) h->stop();
}

RIME_JNI(jboolean, syncRimeUserData)(JNIEnv*, jclass) {
  auto h = host();
  return h && h->sync();
}

// ---------------------------------------------------------------- 按键与候选

RIME_JNI(jboolean, processRimeKey)(JNIEnv*, jclass, jint keycode, jint mask) {
  auto h = host();
  return h && h->key(keycode, mask);
}

RIME_JNI(jboolean, simulateRimeKeySequence)(JNIEnv* env, jclass, jstring key_sequence) {
  auto h = host();
  return h && h->keys(utf8(env, key_sequence));
}

RIME_JNI(jboolean, commitRimeComposition)(JNIEnv*, jclass) {
  auto h = host();
  return h && h->commit();
}

RIME_JNI(void, clearRimeComposition)(JNIEnv*, jclass) {
  if (auto h = host()) h->clear();
}

RIME_JNI(jboolean, selectRimeCandidate)(JNIEnv*, jclass, jint index) {
  auto h = host();
  return h && index >= 0 && h->select(static_cast<size_t>(index));
}

RIME_JNI(jboolean, deleteRimeCandidate)(JNIEnv*, jclass, jint index) {
  auto h = host();
  return h && index >= 0 && h->forget(static_cast<size_t>(index));
}

RIME_JNI(jboolean, candidateRimeAction)(JNIEnv* env, jclass, jint index, jstring action) {
  auto h = host();
  return h && index >= 0 && h->act(static_cast<size_t>(index), utf8(env, action));
}

RIME_JNI(jboolean, changeRimeCandidatePage)(JNIEnv*, jclass, jboolean backward) {
  auto h = host();
  return h && h->page(backward);
}

RIME_JNI(jobjectArray, getRimeCandidates)(JNIEnv* env, jclass, jint start_index, jint limit) {
  auto h = host();
  if (!h || start_index < 0 || limit <= 0) return candidate_array(env, {});
  return candidate_array(env, h->candidates(static_cast<size_t>(start_index), static_cast<size_t>(limit)));
}

RIME_JNI(jstring, getRimeRawInput)(JNIEnv* env, jclass) {
  auto h = host();
  return jstr(env, h ? h->input() : "");
}

RIME_JNI(void, setRimeCaretPos)(JNIEnv*, jclass, jint caret_pos) {
  if (auto h = host()) h->set_caret(std::max(0, caret_pos));
}

RIME_JNI(void, notifyRimeHostEdit)(JNIEnv*, jclass, jint kind, jint count) {
  if (auto h = host()) h->host_edit(kind, count);
}

// 0 = 不需要补刷
RIME_JNI(jlong, getRimeLateQuery)(JNIEnv*, jclass) {
  auto h = host();
  return h ? static_cast<jlong>(h->late()) : 0;
}

RIME_JNI(jboolean, refreshRimeQuery)(JNIEnv*, jclass, jlong query) {
  auto h = host();
  return h && h->refresh(static_cast<uint64_t>(query));
}

// ---------------------------------------------------------------- 状态

RIME_JNI(jobject, getRimeCommit)(JNIEnv* env, jclass) {
  auto h = host();
  return commit_object(env, h ? h->take_commit() : "");
}

RIME_JNI(jobject, getRimeComposition)(JNIEnv* env, jclass) {
  auto h = host();
  return composition_object(env, h ? h->view() : SnapshotData());
}

RIME_JNI(jobject, getRimeStatus)(JNIEnv* env, jclass) {
  auto h = host();
  return status_object(env, h ? h->view() : SnapshotData());
}

RIME_JNI(jstring, getCurrentRimeSchema)(JNIEnv* env, jclass) {
  auto h = host();
  return jstr(env, h ? h->view().schema_id : ".default");
}

// 一次按键之后前端要的全部内容：上屏文字（取走）、编码栏、前 16 个候选、状态
RIME_JNI(jobject, getRimeResponse)(JNIEnv* env, jclass) {
  constexpr size_t kFirst = 16;
  auto h = host();
  const SnapshotData d = h ? h->view() : SnapshotData();
  const auto list = h ? h->candidates(0, kFirst) : std::vector<std::pair<std::string, std::string>>();
  JRef<> commit(env, commit_object(env, h ? h->take_commit() : ""));
  JRef<> composition(env, composition_object(env, d));
  JRef<> status(env, status_object(env, d));
  JRef<jobjectArray> items(env, candidate_array(env, list));
  const jint total = list.size() < kFirst ? static_cast<jint>(list.size()) : -1;   // -1：后面还有，不知道一共多少
  const jint highlighted = h ? std::max(0, h->highlighted()) : 0;
  JRef<> candidates(env, env->NewObject(g_bulk.cls, g_bulk.init, total, highlighted, *items));
  return env->NewObject(g_response.cls, g_response.init, *commit, *composition, *candidates, *status);
}

RIME_JNI(void, setRimeOption)(JNIEnv* env, jclass, jstring option, jboolean value) {
  if (auto h = host()) h->set_option(utf8(env, option), value);
}

RIME_JNI(jboolean, getRimeOption)(JNIEnv* env, jclass, jstring option) {
  auto h = host();
  return h && h->option(utf8(env, option));
}

// ---------------------------------------------------------------- 造词工坊、小黑屋

RIME_JNI(jstring, validateFormulaYaml)(JNIEnv* env, jclass, jstring yaml) {
  return jstr(env, yaml ? suzu::logic::formula_validate_json(utf8(env, yaml)) : "{}");
}

// query 只借用，调用期间须保留
static SuzuPhraseFilter phrase_filter(const std::string& query, jint from, jint to, bool by_count) {
  SuzuPhraseFilter f{};
  f.struct_size = sizeof f;
  f.query = query.c_str();
  f.day_from = from;
  f.day_to = to;
  f.sort = by_count ? SUZU_PHRASE_SORT_COUNT : SUZU_PHRASE_SORT_RECENT;
  return f;
}

RIME_JNI(jstring, listDeletedWordsJson)(JNIEnv* env, jclass, jstring query, jint offset, jint limit) {
  auto h = host();
  return jstr(env, h ? h->deleted_words(utf8(env, query), offset, limit) : "{}");
}

RIME_JNI(jstring, restoreDeletedWordJson)(JNIEnv* env, jclass, jstring dict_name, jstring raw_code, jstring text) {
  auto h = host();
  return jstr(env, h ? h->restore_deleted(utf8(env, dict_name), utf8(env, raw_code), utf8(env, text)) : "{}");
}

RIME_JNI(jstring, listPhrasesJson)(JNIEnv* env, jclass, jstring query, jint from, jint to, jboolean by_count, jint offset, jint limit) {
  auto h = host();
  const std::string q = utf8(env, query);
  return jstr(env, h ? h->phrases(phrase_filter(q, from, to, by_count == JNI_TRUE), offset, limit) : "{}");
}

RIME_JNI(jint, removeRimePhrases)(JNIEnv* env, jclass, jstring items) {
  auto h = host();
  return h ? h->remove_phrases(utf8(env, items)) : -1;
}

RIME_JNI(jint, removeRimePhrasesMatching)(JNIEnv* env, jclass, jstring query, jint from, jint to, jstring keep) {
  auto h = host();
  const std::string q = utf8(env, query);
  return h ? h->remove_phrases_matching(phrase_filter(q, from, to, false), utf8(env, keep)) : -1;
}

RIME_JNI(jboolean, clearRimePhrases)(JNIEnv*, jclass) {
  auto h = host();
  return h && h->clear_phrases() ? JNI_TRUE : JNI_FALSE;
}

// ---------------------------------------------------------------- 配置。peer 指向一份 shared_ptr，0 表示没有

CONFIG_JNI(jlong, openRimeConfig)(JNIEnv* env, jclass, jstring config_id) {
  auto h = host();
  Config c = h ? h->config(utf8(env, config_id)) : nullptr;
  return c ? reinterpret_cast<jlong>(new Config(std::move(c))) : 0;
}

CONFIG_JNI(void, closeRimeConfig)(JNIEnv*, jclass, jlong peer) { delete reinterpret_cast<Config*>(peer); }

CONFIG_JNI(jobject, getRimeConfigInt)(JNIEnv* env, jclass, jlong peer, jstring key) {
  const auto v = (*reinterpret_cast<Config*>(peer))->get_int(utf8(env, key));
  return v ? env->NewObject(g_integer.cls, g_integer.init, static_cast<jint>(*v)) : nullptr;
}

CONFIG_JNI(jstring, getRimeConfigString)(JNIEnv* env, jclass, jlong peer, jstring key) {
  const auto v = (*reinterpret_cast<Config*>(peer))->get_string(utf8(env, key));
  return v ? jstr(env, *v) : nullptr;
}

CONFIG_JNI(jobjectArray, getRimeConfigListItemPath)(JNIEnv* env, jclass, jlong peer, jstring key) {
  return string_array(env, (*reinterpret_cast<Config*>(peer))->list_paths(utf8(env, key)));
}

// ---------------------------------------------------------------- 用户词典管理

USERDICT_JNI(jobjectArray, getUserDictList)(JNIEnv* env, jclass) {
  auto h = host();
  return string_array(env, h ? h->dictionaries() : std::vector<std::string>());
}

USERDICT_JNI(jboolean, backupUserDict)(JNIEnv* env, jclass, jstring dict_name) {
  auto h = host();
  return h && h->backup(utf8(env, dict_name));
}

USERDICT_JNI(jboolean, restoreUserDict)(JNIEnv* env, jclass, jstring snapshot_file) {
  auto h = host();
  return h && h->restore(utf8(env, snapshot_file)) >= 0;
}

USERDICT_JNI(jint, exportUserDict)(JNIEnv* env, jclass, jstring dict_name, jstring text_file) {
  auto h = host();
  return h ? h->export_text(utf8(env, dict_name), utf8(env, text_file)) : -1;
}

USERDICT_JNI(jint, importUserDict)(JNIEnv* env, jclass, jstring dict_name, jstring text_file) {
  auto h = host();
  return h ? h->import_text(utf8(env, dict_name), utf8(env, text_file)) : -1;
}

USERDICT_JNI(jint, importOldUserDict)(JNIEnv* env, jclass, jstring dict_name) {
  auto h = host();
  return h ? h->import_old(utf8(env, dict_name)) : -1;
}
