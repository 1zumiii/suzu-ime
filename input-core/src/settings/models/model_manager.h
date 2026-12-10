#pragma once

#include <string>

#include "suzu_core.h"

namespace suzu::input::models {

// 计算文件的 SHA-256（小写十六进制，64 字符）。失败返回 false。
bool sha256_file(const std::string & utf8_path, std::string * out_hex, uint64_t * out_size = nullptr);

// 解析 models.json 并结合本地 models_dir / user_data_dir 返回模型列表与状态 JSON。
SuzuStatus catalog_json(const std::string & catalog_path,
                        const std::string & models_dir,
                        const std::string & user_data_dir,
                        std::string * out_json);

// 校验已下载到暂存位置的模型（及可选词表）的 SHA-256 与大小，通过后原子安装到 models_dir。
SuzuStatus install_staged(const std::string & catalog_path,
                          const std::string & model_id,
                          const std::string & staged_model_path,
                          const std::string & staged_vocab_path,
                          const std::string & models_dir,
                          const std::string & user_data_dir,
                          std::string * out_error_json);

// 切换当前激活模型（原子写入 state/active_model.json，并同步名录推荐参数）。
SuzuStatus activate(const std::string & catalog_path,
                    const std::string & model_id,
                    const std::string & models_dir,
                    const std::string & user_data_dir,
                    std::string * out_error_json);

// 删除一个已下载模型的文件与词表。正在使用的模型返回 SUZU_E_VALIDATION（code "model_in_use"），
// 名录里没有返回 SUZU_E_NOT_FOUND，文件删不掉返回 SUZU_E_IO。没装过的模型直接返回成功
SuzuStatus remove(const std::string & catalog_path,
                  const std::string & model_id,
                  const std::string & models_dir,
                  const std::string & user_data_dir,
                  std::string * out_error_json);

}  // namespace suzu::input::models
