// SPDX-FileCopyrightText: 2015 - 2024 Rime community
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <rime_api.h>

#include <memory>
#include <string>
#include <vector>

#include "frontend.h"
#include "jni-utils.h"
#include "objconv.h"
#include "session.h"
#include "suzu_native.h"
#include "dicts/deploy.h"

#define MAX_BUFFER_LENGTH 2048

extern void rime_require_module_octagram();
extern void rime_require_module_predict();
// librime is compiled as a static library, we have to link modules explicitly
static void declare_librime_module_dependencies() {
  rime_require_module_octagram();
  rime_require_module_predict();
}

class Rime {
 public:
  Rime() : rime(rime_get_api()) {}
  Rime(Rime const&) = delete;
  void operator=(Rime const&) = delete;

  static Rime& Instance() {
    static Rime instance;
    return instance;
  }

  // 拆成两步：prepare 之后 levers 接口可用、还没有会话打开用户词典，App 在此做迁移，再开始维护（部署）
  void prepare(const RimeNotificationHandler& notificationHandler) {
    if (!rime) return;
    const char* userDir = getenv("RIME_USER_DATA_DIR");
    const char* sharedDir = getenv("RIME_SHARED_DATA_DIR");
    const char* versionName = getenv("RIME_DISTRIBUTION_VERSION");

    RIME_STRUCT(RimeTraits, trime_traits)
    trime_traits.shared_data_dir = sharedDir;
    trime_traits.user_data_dir = userDir;
    trime_traits.log_dir = "";  // set empty log_dir to log to logcat only
    trime_traits.app_name = "rime.trime";
    trime_traits.distribution_name = "Trime";
    trime_traits.distribution_code_name = "trime";
    trime_traits.distribution_version = versionName;

    rime->setup(&trime_traits);
    rime->initialize(&trime_traits);
    // Suzu 原生管线的占位组件，必须在创建任何会话之前注册
    suzu_jni::register_components();
    // 提前加载 deployer 模块，迁移要在部署前跑 installation_update（模块加载可重复，维护开始时不会再加载一次）
    rime->deployer_initialize(&trime_traits);
    rime->set_notification_handler(notificationHandler, GlobalRef->jvm);
  }

  void startMaintenance(bool fullCheck) {
    if (!rime) return;
    suzu_jni::release_deleted_words_state();
    rime->start_maintenance(fullCheck);
  }

  bool deploySchema(std::string_view schemaFile) {
    return rime->deploy_schema(schemaFile.data());
  }

  bool deployConfigFile(std::string_view configFile,
                        std::string_view versionKey) {
    return rime->deploy_config_file(configFile.data(), versionKey.data());
  }

  bool processKey(int keycode, int mask) {
    return suzu_jni::process_key(session(), keycode, mask);
  }

  bool simulateKeySequence(const std::string& sequence) {
    return suzu_jni::simulate_key_sequence(session(), sequence);
  }

  bool commitComposition() { return rime->commit_composition(session()); }

  void clearComposition() { rime->clear_composition(session()); }

  std::unique_ptr<CommitProto> commit() {
    return suzu_jni::commit(session());
  }

  std::unique_ptr<ContextProto> context(bool includeMenu = true) {
    return suzu_jni::context(session(), includeMenu);
  }

  std::unique_ptr<StatusProto> status() {
    RIME_STRUCT(RimeStatus, data)
    if (rime->get_status(session(), &data)) {
      auto p = std::make_unique<StatusProto>(&data);
      rime->free_status(&data);
      return p;
    }
    return std::make_unique<StatusProto>();
  }

  void setOption(std::string_view key, bool value) {
    rime->set_option(session(), key.data(), value);
  }

  bool getOption(std::string_view key) {
    return rime->get_option(session(), key.data());
  }

  std::string getProperty(std::string_view key) {
    char buf[64] = {0};
    if (!rime->get_property(session(), key.data(), buf, sizeof(buf))) buf[0] = 0;
    return buf;
  }

  std::string currentSchemaId() {
    char result[MAX_BUFFER_LENGTH];
    return rime->get_current_schema(session(), result, MAX_BUFFER_LENGTH)
               ? result
               : "";
  }

  std::vector<SchemaItem> schemaList() {
    std::vector<SchemaItem> result;
    RimeSchemaList list{};
    if (rime->get_schema_list(&list)) {
      result = SchemaItem::fromCList(list);
      rime->free_schema_list(&list);
    }
    return std::move(result);
  }

  bool selectSchema(std::string_view schemaId) {
    return rime->select_schema(session(), schemaId.data());
  }

  std::string rawInput() {
    auto cStr = rime->get_input(session());
    return cStr ? cStr : "";
  }

  size_t caretPosition() { return rime->get_caret_pos(session()); }

  void setCaretPosition(size_t caretPos) {
    rime->set_caret_pos(session(), caretPos);
  }

  bool selectCandidate(size_t index, bool global) {
    return suzu_jni::select_candidate(session(), index, global);
  }

  bool deleteCandidate(size_t index, bool global) {
    return suzu_jni::delete_candidate(session(), index, global);
  }

  bool changePage(bool backward) {
    return suzu_jni::change_page(session(), backward);
  }

  bool candidateAction(size_t index, const std::string& action) {
    return suzu_jni::candidate_action(session(), index, action);
  }

  std::vector<CandidateProto> getCandidates(int startIndex, int limit) {
    return suzu_jni::candidates(session(), startIndex, limit);
  }

  std::tuple<int, int, std::vector<CandidateProto>> getBulkCandidates() {
    return suzu_jni::bulk_candidates(session(), 16);
  }

  bool untouched() { return suzu_jni::untouched(session(false)); }
  int64_t composeGeneration() { return suzu_jni::compose_generation(session(false)); }
  void hostEdit(int kind, int count) { suzu_jni::host_edit(session(false), kind, count); }

  void exit() {
    suzu_jni::drop();
    session_.reset();
    rime->finalize();
  }

  bool sync() {
    suzu_jni::drop();
    session_.reset();
    return rime->sync_user_data();
  }

 private:
  RimeApi* rime;
  std::shared_ptr<SessionHolder> session_;

  RimeSessionId session(bool requestNewSession = true) {
    if (!session_ && requestNewSession) {
      try {
        auto newSession = std::make_shared<SessionHolder>();
        session_ = newSession;
      } catch (...) {
        session_ = nullptr;
      }
    }
    if (!session_) {
      return 0;
    }
    return session_->id();
  }
};

GlobalRefSingleton* GlobalRef;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* jvm, void* reserved) {
  GlobalRef = new GlobalRefSingleton(jvm);
  declare_librime_module_dependencies();
  return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL Java_com_osfans_trime_core_Rime_prepareRime(
    JNIEnv* env, jclass clazz, jstring shared_dir, jstring user_dir,
    jstring version_name) {
  // for rime shared data dir
  setenv("RIME_SHARED_DATA_DIR", CString(env, shared_dir), 1);
  // for rime user data dir
  setenv("RIME_USER_DATA_DIR", CString(env, user_dir), 1);
  setenv("RIME_DISTRIBUTION_VERSION", CString(env, version_name), 1);

  auto notificationHandler = [](void* context_object, RimeSessionId session_id,
                                const char* message_type,
                                const char* message_value) {
    // 部署后验证词库用的临时会话：通知不转给上层
    if (suzu::input::dicts::is_probe_session(session_id)) return;
    auto env = GlobalRef->AttachEnv();
    int type = 0;  // unknown
    if (strcmp(message_type, "schema") == 0) {
      type = 1;
    } else if (strcmp(message_type, "option") == 0) {
      // 超时补刷切换的内部选项只用来触发重算，不通知上层
      if (message_value && strstr(message_value, "_suzu_refresh")) return;
      type = 2;
    } else if (strcmp(message_type, "deploy") == 0) {
      type = 3;
    }
    auto vararg = JRef<jobjectArray>(
        env, env->NewObjectArray(1, GlobalRef->Object, nullptr));
    env->SetObjectArrayElement(vararg, 0, JString(env, message_value));
    env->CallStaticVoidMethod(GlobalRef->Rime, GlobalRef->HandleRimeMessage,
                              type, *vararg);
  };

  Rime::Instance().prepare(notificationHandler);
}

// 部署任务（如 installation_update：设置同步目录与 installation_id，levers 的 backup 依赖它）
extern "C" JNIEXPORT jboolean JNICALL Java_com_osfans_trime_core_Rime_runRimeTask(
    JNIEnv* env, jclass /* thiz */, jstring task_name) {
  return rime_get_api()->run_task(CString(env, task_name));
}

extern "C" JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_startRimeMaintenance(JNIEnv* env,
                                                     jclass /* thiz */,
                                                     jboolean full_check) {
  Rime::Instance().startMaintenance(full_check);
}

extern "C" JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_exitRime(JNIEnv* env, jclass /* thiz */) {
  Rime::Instance().exit();
}

// deployment
extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_deployRimeSchemaFile(JNIEnv* env,
                                                     jclass /* thiz */,
                                                     jstring schema_file) {
  return Rime::Instance().deploySchema(*CString(env, schema_file));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_deployRimeConfigFile(JNIEnv* env,
                                                     jclass /* thiz */,
                                                     jstring file_name,
                                                     jstring version_key) {
  return Rime::Instance().deployConfigFile(*CString(env, file_name),
                                           *CString(env, version_key));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_syncRimeUserData(JNIEnv* env,
                                                 jclass /* thiz */) {
  return Rime::Instance().sync();
}

// input
extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_processRimeKey(JNIEnv* env, jclass /* thiz */,
                                               jint keycode, jint mask) {
  return Rime::Instance().processKey(keycode, mask);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_commitRimeComposition(JNIEnv* env,
                                                      jclass /* thiz */) {
  return Rime::Instance().commitComposition();
}

extern "C" JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_clearRimeComposition(JNIEnv* env,
                                                     jclass /* thiz */) {
  Rime::Instance().clearComposition();
}

// output
extern "C" JNIEXPORT jobject JNICALL
Java_com_osfans_trime_core_Rime_getRimeCommit(JNIEnv* env, jclass /* thiz */) {
  auto commit = Rime::Instance().commit();
  return rimeCommitToJObject(env, *commit);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_osfans_trime_core_Rime_getRimeContext(JNIEnv* env, jclass /* thiz */) {
  auto context = Rime::Instance().context();
  return rimeContextToJObject(env, *context);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_osfans_trime_core_Rime_getRimeStatus(JNIEnv* env, jclass /* thiz */) {
  auto status = Rime::Instance().status();
  return rimeStatusToJObject(env, *status);
}

// runtime options
extern "C" JNIEXPORT void JNICALL Java_com_osfans_trime_core_Rime_setRimeOption(
    JNIEnv* env, jclass /* thiz */, jstring option, jboolean value) {
  Rime::Instance().setOption(*CString(env, option), value);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_getRimeOption(JNIEnv* env, jclass /* thiz */,
                                              jstring option) {
  return Rime::Instance().getOption(*CString(env, option));
}

// 会话属性（方案组件用 context 的 set_property 写入），不存在时返回空串
extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_getRimeProperty(JNIEnv* env, jclass /* thiz */,
                                                jstring prop) {
  return env->NewStringUTF(Rime::Instance().getProperty(*CString(env, prop)).c_str());
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_osfans_trime_core_Rime_getRimeSchemaList(JNIEnv* env,
                                                  jclass /* thiz */) {
  return rimeSchemaListToJObjectArray(env, Rime::Instance().schemaList());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_getCurrentRimeSchema(JNIEnv* env,
                                                     jclass /* thiz */) {
  return env->NewStringUTF(Rime::Instance().currentSchemaId().c_str());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_selectRimeSchema(JNIEnv* env, jclass /* thiz */,
                                                 jstring schema_id) {
  return Rime::Instance().selectSchema(*CString(env, schema_id));
}

// testing
extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_simulateRimeKeySequence(JNIEnv* env,
                                                        jclass /* thiz */,
                                                        jstring key_sequence) {
  return Rime::Instance().simulateKeySequence(CString(env, key_sequence));
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_getRimeRawInput(JNIEnv* env,
                                                jclass /* thiz */) {
  return env->NewStringUTF(Rime::Instance().rawInput().data());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_osfans_trime_core_Rime_getRimeCaretPos(JNIEnv* env,
                                                jclass /* thiz */) {
  return static_cast<jint>(Rime::Instance().caretPosition());
}

extern "C" JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_setRimeCaretPos(JNIEnv* env, jclass /* thiz */,
                                                jint caret_pos) {
  Rime::Instance().setCaretPosition(caret_pos);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_selectRimeCandidate(JNIEnv* env,
                                                    jclass /* thiz */,
                                                    jint index,
                                                    jboolean global) {
  return Rime::Instance().selectCandidate(index, global);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_deleteRimeCandidate(JNIEnv* env,
                                                    jclass /* thiz */,
                                                    jint index,
                                                    jboolean global) {
  return Rime::Instance().deleteCandidate(index, global);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_candidateRimeAction(JNIEnv* env,
                                                    jclass /* thiz */,
                                                    jint index,
                                                    jstring action) {
  if (index < 0) return false;
  return Rime::Instance().candidateAction(static_cast<size_t>(index),
                                          *CString(env, action));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_changeRimeCandidatePage(JNIEnv* env,
                                                        jclass clazz,
                                                        jboolean backward) {
  return Rime::Instance().changePage(backward);
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_osfans_trime_core_Rime_getRimeCandidates(JNIEnv* env, jclass clazz,
                                                  jint start_index,
                                                  jint limit) {
  return rimeCandidateListToJObjectArray(
      env, Rime::Instance().getCandidates(start_index, limit));
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_osfans_trime_core_Rime_getRimeResponse(JNIEnv* env, jclass clazz,
                                                jboolean paging_mode) {
  auto commit = Rime::Instance().commit();
  // the menu is only needed in paging mode, otherwise its candidates would be
  // duplicated by the bulk candidates query below
  auto context = Rime::Instance().context(paging_mode);
  auto status = Rime::Instance().status();
  auto jCommit = JRef(env, rimeCommitToJObject(env, *commit));
  auto jComposition =
      JRef(env, rimeCompositionToJObject(env, context->composition));
  auto jStatus = JRef(env, rimeStatusToJObject(env, *status));
  // keep the local references alive until RimeResponse is constructed below
  jobject jCandidates = nullptr;
  if (paging_mode) {
    // the candidate layout is queried right where the page is built, so the
    // consumer does not need a separate rime option round-trip per key
    auto& rime = Rime::Instance();
    bool is_horizontal_layout =
        rime.getOption("_linear") || rime.getOption("_horizontal");
    jCandidates =
        rimeCandidatesPagedToJObject(env, context->menu, is_horizontal_layout);
  } else {
    auto [size, highlighted, list] = Rime::Instance().getBulkCandidates();
    auto jList =
        JRef<jobjectArray>(env, rimeCandidateListToJObjectArray(env, list));
    jCandidates =
        env->NewObject(GlobalRef->CandidatesBulk, GlobalRef->CandidatesBulkInit,
                       size, highlighted, *jList);
  }
  return rimeResponseToJObject(env, jCommit, jComposition, jCandidates,
                               jStatus);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_getRimeUntouched(JNIEnv* env, jclass clazz) {
  return Rime::Instance().untouched();
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_osfans_trime_core_Rime_getRimeComposeGen(JNIEnv* env, jclass clazz) {
  return Rime::Instance().composeGeneration();
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_validateFormulaYaml(JNIEnv* env, jclass clazz,
                                                    jstring yaml) {
  if (!yaml) return env->NewStringUTF("{}");
  std::string s = CString(env, yaml);
  std::string out = suzu_jni::validate_formula_yaml(s);
  return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_notifyRimeHostEdit(JNIEnv* env, jclass clazz,
                                                   jint kind, jint count) {
  Rime::Instance().hostEdit(kind, count);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_listDeletedWordsJson(JNIEnv* env, jclass clazz,
                                                     jstring user_dir,
                                                     jstring query,
                                                     jint offset,
                                                     jint limit) {
  std::string dir = user_dir ? std::string(CString(env, user_dir)) : std::string();
  std::string q = query ? std::string(CString(env, query)) : std::string();
  std::string out = suzu_jni::deleted_words_list_json(dir, q, offset, limit);
  return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_osfans_trime_core_Rime_restoreDeletedWordJson(JNIEnv* env, jclass clazz,
                                                       jstring user_dir,
                                                       jstring dict_name,
                                                       jstring raw_code,
                                                       jstring text) {
  std::string dir = user_dir ? std::string(CString(env, user_dir)) : std::string();
  std::string d = dict_name ? std::string(CString(env, dict_name)) : std::string();
  std::string c = raw_code ? std::string(CString(env, raw_code)) : std::string();
  std::string t = text ? std::string(CString(env, text)) : std::string();
  std::string out = suzu_jni::deleted_word_restore_json(dir, d, c, t);
  return env->NewStringUTF(out.c_str());
}
