// 组合推理（Pleroma 预览）的设置：模型库清单与用户的组合选择。对应 suzu_core.h 的 suzu_pleroma_*。
//
// 文件：
//   - 模型库：<用户目录>/pleroma/library.json，列出可选的模型（文件、词表、说明）与推荐组合。
//     核心不内置任何模型名或组合，换库只需改这份清单。
//   - 选择：<用户目录>/suzu_pleroma.yaml（补丁格式，键都以 pleroma/ 开头），输入法经运行时覆盖层热更新，
//     改模型或权重后不用重新部署。没有这个文件或 enabled 为 false 时，输入法与原来的单模型完全相同。
#pragma once

#include <string>

#include "suzu_core.h"

namespace suzu::input::pleroma {

// 模型库：{"dir": 目录, "models": [{id, title, note, file, vocab, model_path, vocab_path, available}],
//          "presets": [{title, a, b, weight_a}], "error": 原因（可选）}
SuzuStatus library_json(const std::string & user_data_dir, std::string * out_json);
// 当前选择：{"enabled", "id_a", "id_b", "weight_a", "schedule", "model_a", "model_b"}，再附上输入法写的加载状态 "status"
SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json);
// 写选择。changes_json 为一层对象：enabled（bool）、id_a、id_b（模型库里的 id）、weight_a（0~1）、schedule（0~2）。
// 未出现的键保持原值。模型 id 按模型库解析成路径；校验失败返回 SUZU_E_VALIDATION，*out_errors 为 {"键": "原因"}，不写文件
SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors);
// 删除模型库里一个模型的文件（清单不动，之后显示为未下载）。词表只在没有别的模型共用时才删。
// 正在使用（已启用的组合里的 A、B，或单独使用的模型）时返回 SUZU_E_VALIDATION；没有这个模型返回 SUZU_E_NOT_FOUND；
// 文件删不掉（例如正被输入法读着）返回 SUZU_E_IO。失败时 *out_errors 为 {"_": "原因"}
SuzuStatus remove_json(const std::string & user_data_dir, const std::string & id, std::string * out_errors);

}  // namespace suzu::input::pleroma
