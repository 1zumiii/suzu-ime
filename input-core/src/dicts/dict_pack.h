// 桌面端主词库更新：内置主词库随安装包放在共享目录，名录（dicts.json）有新版时，设置应用下载词库包并解压，
// 由这里换进用户目录。Rime 和 AI 候选生成都先查用户目录，用户目录里的这一份就盖住内置的那份。
//
// 用户目录里属于下载版本的文件：
//   cn_dicts_<包名>/、cn_dicts_<包名>_cell/   词库包的词库
//   <主词典>.dict.yaml                        由包里的 pack.main.yaml 改名而来，导入上面两个目录
//   suzu_pack.yaml                            方案补丁：方案显示名、AI 候选生成的词典目录
//   dict_pack.lock                            包名、提交，以及下载时内置词库的提交（bundled）
//
// 安装包升级换了内置词库后（共享目录的提交和 bundled 不同），内置的那份不比下载的旧，
// 输入法部署前由 reconcile 删掉下载版本，回到内置词库。安卓有自己的词库包机制，不调这里。
#pragma once

#include <string>

#include "suzu_core.h"

namespace suzu::input::dict_pack {

// {"pack": 包名, "commit": 正在用的提交, "bundled_commit": 内置的提交, "downloaded": 是否在用下载版本}
SuzuStatus status(const std::string & user_dir, const std::string & shared_dir, std::string * out_json);

// staging_dir 是解压后的词库包（里面只有 cn_dicts_<包名>/ 和可选的 cn_dicts_<包名>_cell/）。
// 校验后换进用户目录，写主词典、补丁和锁文件，再按新主词库重新合并用户导入词库。成功后调用方请求部署。
// 失败返回非 SUZU_OK，out_json 为 {"error": 原因}；原来的文件不动
SuzuStatus install(const std::string & user_dir, const std::string & shared_dir, const std::string & staging_dir,
                   std::string * out_json);

// 输入法部署前：下载版本已不比内置的新时删掉它。返回是否删了（删了要完整检查）
bool reconcile(const std::string & user_dir, const std::string & shared_dir);

}  // namespace suzu::input::dict_pack
