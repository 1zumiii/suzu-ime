// 组合推理（Pleroma）的设置：模型库清单与用户的组合选择。对应 suzu_core.h 的 suzu_pleroma_*。
//
// 文件：
//   - 模型库：随安装包发的名录 pleroma.json（catalog）；没有时读 <用户目录>/pleroma/library.json（开发时手放的清单）。
//     名录列出可选的模型（文件、词表、下载来源、校验值、所需特性）与推荐组合。核心不内置任何模型名或组合。
//   - 模型文件：下载到 <用户目录>/pleroma/。“模型”页的下载目录（models_dir）里已有 SHA-256 一致的同一文件时，
//     直接引用那个路径，不再下载、不复制。
//   - 选择：<用户目录>/suzu_pleroma.yaml（补丁格式，键都以 pleroma/ 开头），输入法经运行时覆盖层热更新，
//     改模型或权重后不用重新部署。没有这个文件或 enabled 为 false 时，输入法与原来的单模型完全相同。
#pragma once

#include <optional>
#include <string>
#include <unordered_map>

#include "suzu_core.h"

namespace suzu::input::pleroma {

// 模型库：{"dir": 目录, "capabilities": [本核心支持的特性],
//          "models": [{id, title, picker_title, note, role, file, vocab, model_path, vocab_path, repo, revision, sha256, size,
//                      vocab_remote, vocab_sha256, vocab_size, available, owned}],
//          "presets": [{id, name, title, a, b, weight_a}], "error": 原因（可选）}
// owned 为 false：模型引用的是“模型”页下载的文件。catalog、models_dir 可为空串
SuzuStatus library_json(const std::string & user_data_dir, std::string * out_json);
SuzuStatus library_json(const std::string & user_data_dir, const std::string & catalog, const std::string & models_dir,
                        std::string * out_json);
// 当前选择：{"enabled", "id_a", "id_b", "weight_a", "schedule", "model_a", "model_b"}，再附上输入法写的加载状态 "status"
SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json);
// 同上；preset（与当前组合一致的预设）按 catalog 的名录匹配
SuzuStatus read_json(const std::string & user_data_dir, const std::string & catalog, const std::string & models_dir,
                     std::string * out_json);
// 写选择。changes_json 为一层对象：enabled（bool）、id_a、id_b（模型库里的 id）、weight_a（0~1）、schedule（0~2）。
// 未出现的键保持原值。模型 id 按模型库解析成路径（已选模型的路径也会重新定位）；
// 校验失败返回 SUZU_E_VALIDATION，*out_errors 为 {"键": "原因"}，不写文件
SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors);
SuzuStatus write_json(const std::string & user_data_dir, const std::string & catalog, const std::string & models_dir,
                      const std::string & changes_json, std::string * out_errors);
// 删除模型库里一个模型的文件（清单不动，之后显示为未下载）。只删库目录里的文件；词表只在没有别的已下载模型共用时才删。
// 正在使用（已启用的组合里的 A、B，或单独使用的模型），或文件是“模型”页下载的（由那边删除）时返回 SUZU_E_VALIDATION；
// 没有这个模型返回 SUZU_E_NOT_FOUND；文件删不掉（例如正被输入法读着）返回 SUZU_E_IO。失败时 *out_errors 为 {"_": "原因"}
SuzuStatus remove_json(const std::string & user_data_dir, const std::string & id, std::string * out_errors);
SuzuStatus remove_json(const std::string & user_data_dir, const std::string & catalog, const std::string & models_dir,
                       const std::string & id, std::string * out_errors);
// 已启用的选择是否正引用 path 这个文件（模型或词表）。“模型”页删除文件前用它检查
bool references(const std::string & user_data_dir, const std::string & path);
// 已启用的选择现在能不能加载。read_json 的 load 与输入法进程加载模型前的检查都用它
bool load_ready(const std::string & user_data_dir);
bool load_ready(const std::string & user_data_dir, const std::unordered_map<std::string, std::string> & selection);
// 名录里这两个模型的预设写的精排占比，不分先后；没有时为空
std::optional<double> refine_default(const std::string & user_data_dir, const std::string & catalog, const std::string & id_a,
                                     const std::string & id_b);

}  // namespace suzu::input::pleroma
