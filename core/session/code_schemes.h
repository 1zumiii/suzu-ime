// 码表方案的读取。方案是 Rime 格式的两个文件，放在用户目录或共享目录的 tables 里：
//   <标识>.schema.yaml  规则（speller、translator、反查的引导键）
//   <词典>.dict.yaml    码表，列的次序由 columns 指定；encoder 是造词的取码规则
//   <拆字>.txt          可选，方案里写 suzu/parts: <拆字>。每行“字<Tab>字根”，用拼音反查时显示
//   <键帽字根>.txt      可选，方案里写 suzu/keys: <键帽字根>。每行“键<Tab>代表字根<Tab>其余字根”，字根之间用空格
// 放进去就能选用，不必改代码。用户目录的同名文件优先。
#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "config/loader.h"
#include "input/code_table.h"

namespace suzu::session {

inline constexpr char kCodeScheme[] = "suzu_table/scheme";       // 设置：用哪个方案，空为拼音
inline constexpr char kCodeMixed[] = "suzu_table/mixed_pinyin";  // 设置：不按引导键也能直接打拼音
inline constexpr char kCodeWords[] = "suzu_table/make_words";    // 设置：把连着上屏的字词记成新词
inline constexpr char kCodeOrder[] = "suzu_table/adjust_order";  // 设置：常选的重码提到前面

struct CodeSchemeInfo {
    std::string id, name;
    char pinyin_key = 0;                      // 先按它再打拼音；0 为没有
};
std::vector<CodeSchemeInfo> list_code_schemes(const std::string & user_dir, const std::string & shared_dir);   // 按标识排序

struct CodeScheme {
    std::string id, name;
    std::shared_ptr<const input::CodeTable> table;
};
// 读不了时 table 为空，err 说明原因。seen 收到找过的文件
CodeScheme load_code_scheme(const std::string & id, const std::string & user_dir, const std::string & shared_dir, const std::string & cache_dir,
                            std::vector<config::Source> * seen, std::string * err);

// 一个键上标的字根，次序同数据
struct CodeKey {
    char key = 0;
    std::vector<std::string> main, more;      // 代表字根、其余字根
};
// 键帽字根。方案没带或用不了时为空；写错的行、不是编码的键忽略
std::vector<CodeKey> load_code_keys(const std::string & id, const std::string & user_dir, const std::string & shared_dir);

}  // namespace suzu::session
