#pragma once

#include <string>

#include "suzu_core.h"

namespace suzu::input::migration {

// 扫描源目录（小狼毫或鼠须管），生成只读导入预览 JSON。绝不修改源目录。
SuzuStatus preview_json(const std::string & source_dir,
                        const std::string & target_user_dir,
                        const std::string & target_models_dir,
                        std::string * out_json);

// 从源目录只读复制到暂存目录，校验后合并到目标目录；失败时自动回滚目标改动。
// options_json 可为空或平面对象：
// {"include_user_dicts":true,"include_custom_configs":true,"include_models":true,"overwrite_existing":false}
SuzuStatus execute_json(const std::string & source_dir,
                        const std::string & target_user_dir,
                        const std::string & target_models_dir,
                        const std::string & staging_dir,
                        const std::string & options_json,
                        std::string * out_result_json);

}  // namespace suzu::input::migration
