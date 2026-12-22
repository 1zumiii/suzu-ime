// 用户导入词库（ime-151）在 librime 部署后的验证：旧引擎（rime_backend.cpp）与安卓 JNI 用。部署前的准备在 install.h。
// 依赖 librime 的 C 接口；纯文件部分在 user_dicts.h，单元测试不链接本文件。
#pragma once
#include <mutex>
#include <string>

#include <rime_api.h>

#include "dicts/install.h"

namespace suzu::input::dicts {

enum class VerifyResult {
    None,          // 没有待验证的合并词库
    Committed,     // 验证通过，已切换
    RolledBack,    // 验证失败，补丁已指回旧词库：要再完整部署一次
    Failed,        // 验证失败，补丁没变，不用重新部署
};

// 部署后：等维护结束，查编译产物，开临时会话按样例词的全拼查候选，通过就提交，否则回滚。
// schema 是挂合并词库的方案（桌面 rime_ice，安卓 suzu）。rime_mu 非空时，试查期间持有它（桌面端与按键串行）。
// 阻塞最多约 2 分钟，桌面端在后台线程调用，安卓在 Rime 线程上调用
VerifyResult verify_after_deploy(RimeApi * api, const std::string & user_dir, const std::string & schema,
                                 std::mutex * rime_mu = nullptr);

// 是不是验证用的临时会话：它的通知不转给前端
bool is_probe_session(RimeSessionId session_id);

const char * verify_result_name(VerifyResult r);

}  // namespace suzu::input::dicts
