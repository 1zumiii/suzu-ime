// 造词工坊：共享规则解析、索引、可逆反查、组内消歧与首位判定（无 librime / 宿主 UI 依赖）。
// 依据 ime-197 设计稿 v0.2 实现。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/host.h"

namespace suzu::logic {

inline constexpr size_t kFormulaMaxFileBytes = 1024 * 1024;  // 1 MiB
inline constexpr size_t kFormulaMaxCompiledItems = 4096;
inline constexpr size_t kFormulaMaxSyllables = 16;
inline constexpr size_t kFormulaMaxOutputCodepoints = 32;
inline constexpr int kFormulaMaxInverseSplits = 2;
inline constexpr int kFormulaMaxInverseEntriesPerSplit = 8;
inline constexpr const char * kFormulaFileName = "suzu_variants.yaml";

enum class FormulaContextMode { Surface, Source };
enum class FormulaInverseKind { None, AAYouBB, AABB, Custom };
enum class FormulaRuleKind { Alias, SetTemplate, Inverse };

struct FormulaCompiledEntry {
    std::string rule_id;
    FormulaRuleKind kind = FormulaRuleKind::Alias;
    std::string compact_spelling;       // 去掉空格的连续拼音，如 "tanjimi"
    std::vector<std::string> syllables; // 规范音节列表，如 {"tan", "ji", "mi"}
    std::string surface;                // 展示与上屏文字，如 "碳基米"
    std::string semantic;               // 仅 context==Source 且与 surface 不同时非空
    std::string source_word;            // 原词（如有）
    int order = 0;                      // 文件内顺序
};

struct FormulaInverseRule {
    std::string rule_id;
    FormulaInverseKind kind = FormulaInverseKind::None;
    FormulaContextMode context = FormulaContextMode::Surface;
    std::string form_template;                 // Custom 时使用，如 "{1}里{1}{2}"
    std::vector<std::string> spelling_tokens;  // Custom 时使用，如 {"{1}", "li", "{1}", "{2}"}
    int order = 0;
};

struct FormulaDiagnostic {
    int line = 0;
    std::string severity;  // "error" 或 "warning"
    std::string code;      // 机器可读错误码
    std::string message;   // 面向用户的中文说明
};

struct FormulaPreviewItem {
    std::string rule_id;
    std::string kind;              // "alias" | "set" | "inverse"
    std::string spelling;          // 带空格的音节串或模板说明
    std::string compact_spelling;  // 连续拼音（可逆模板为空）
    std::string surface;           // 输出文字或模板
    std::string semantic;          // 下一段模型上文（空表示沿用原文）
    bool has_conflict = false;
    std::string conflict_note;
};

// 不可变规则快照：一次组字期间固定版本，线程安全共享
struct FormulaSnapshot {
    uint64_t version = 0;
    // 优先级 1：指定读音（显式别名）；优先级 2：词集套用。每个 compact_spelling 按文件顺序存
    std::unordered_map<std::string, std::vector<FormulaCompiledEntry>> alias_index;
    std::unordered_map<std::string, std::vector<FormulaCompiledEntry>> set_index;
    // 优先级 3：可逆模板（按文件顺序）
    std::vector<FormulaInverseRule> inverse_rules;
    size_t compiled_item_count = 0;

    bool empty() const {
        return alias_index.empty() && set_index.empty() && inverse_rules.empty();
    }
};

struct FormulaCompileResult {
    bool ok = false;
    std::shared_ptr<const FormulaSnapshot> snapshot;
    std::vector<FormulaDiagnostic> errors;
    std::vector<FormulaDiagnostic> warnings;
    std::vector<FormulaPreviewItem> previews;
};

// 解析并编译 suzu_variants.yaml 文本。核心与三端设置页共用同一套校验与预览逻辑。
FormulaCompileResult compile_variants_yaml(std::string_view yaml_text, uint64_t version = 1);

// 校验并输出 JSON（供桌面 C API 与 Android JNI 传递给设置页直接渲染错误、警告和预览）。
std::string formula_validate_json(std::string_view yaml_text);

// 规则文件存储与热重载：
// - 文件不存在时返回空快照（默认空，零开销）
// - 校验失败保留上一个有效快照；首次加载失败仅禁用公式（返回空快照）
// - 调用方在组字之外调用 refresh()，组字开始时取 current() 固定快照版本
class FormulaStore {
public:
    FormulaStore();

    std::shared_ptr<const FormulaSnapshot> current() const;
    void refresh(const std::string & user_dir, bool force = false);
    // 仅供测试直接注入文本（不落盘）
    FormulaCompileResult load_from_string_for_test(std::string_view yaml_text);
    void clear();

private:
    mutable std::mutex mu_;
    std::shared_ptr<const FormulaSnapshot> snap_;
    std::string last_path_;
    bool has_file_ = false;
    int64_t last_mtime_ = 0;
    uintmax_t last_size_ = 0;
    int64_t last_check_sec_ = 0;
    uint64_t next_version_ = 1;
};

// 合法标准全拼音节检查（小写 a-z）
bool is_valid_pinyin_syllable(std::string_view syl);

// 检查带显式隔音边界（' 或空格）的输入是否与目标音节序列一致（不切破任何音节）
bool match_explicit_boundaries(std::string_view raw_input, const std::vector<std::string> & syllables);

// 可逆模板切分结果：一对合法音节 (A, B)
struct InverseSplit {
    std::string a;
    std::string b;
};

// 按切分位置升序枚举合法 (A, B) 切分，保留用户显式隔音边界，最多返回 max_splits 种
std::vector<InverseSplit> enumerate_inverse_splits(std::string_view raw_input, FormulaInverseKind kind,
                                                   int max_splits = kFormulaMaxInverseSplits);

// 按 Unicode 码点判定是否为自然叠词：XXYY（4 汉字）或 XX又YY（5 汉字），X 与 Y 可相同
bool is_natural_reduplication(std::string_view text);

// 首位判定用的普通候选摘要（解耦 NativeSession 的 Entry 类型）
struct FormulaNormalCandView {
    std::string text;
    std::string type;
    size_t start = 0;
    size_t end = 0;
    bool pinned = false;                // 用户置顶
    bool protected_mapping = false;     // 受保护的候选映射前缀（如固定映射/emoji）
    bool confirmed_split = false;       // 有明确证据表明是散拼（如 Rime sentence）
    bool confirmed_whole_word = false;  // 覆盖全码的词库整词或用户整词（phrase / user_phrase）
};

struct FormulaInsertDecision {
    bool insert = false;
    size_t position = 0;
    std::string reason;  // 诊断/测试用：no_menu, duplicate, natural_redup, whole_or_unknown, split_top, after_prefix...
};

// 严格按 ime-197 v0.2 §4.1 的 6 条顺序决定公式候选是否插入及插入位置
FormulaInsertDecision decide_formula_position(const std::vector<FormulaNormalCandView> & normal_list,
                                              std::string_view formula_surface,
                                              size_t input_len);

// 公式评估输入与输出
struct FormulaEvalInput {
    std::string raw_input;          // 原始拼音编码（可含 ' 或空格）
    std::string model_context;      // 模型上文（仅多解消歧时用）
    bool ai_enabled = false;        // AI 重排开启
    bool restricted = false;        // 受限输入（不启用公式请求和语义映射）
    bool allow_submit_async = true;
    std::unordered_set<std::string> * submitted = nullptr;
    std::string scope = {};
};

struct FormulaMatchResult {
    bool matched = false;
    FormulaRuleKind kind = FormulaRuleKind::Alias;
    std::string rule_id;
    std::string surface;            // 片段展示与上屏文字
    std::string semantic;           // 片段还原语义（仅当需要还原且非受限时非空）
    std::string chosen_source;      // 选中的原词（如有）

    // 片段在原始输入中的左闭右开字节区间 [span_start, span_end)
    size_t span_start = 0;
    size_t span_end = 0;
    std::string prefix_raw;         // raw_input[0, span_start)
    std::string suffix_raw;         // raw_input[span_end, len)

    // 组内消歧与可观测统计字段（供异步补刷与验收用）
    bool pending_async = false;     // 多解且异步打分尚未就绪（已走回退，等待补刷）
    bool used_model = false;        // 本次胜者由模型分数选出
    bool used_fallback = false;     // 多解时走了确定性回退
    bool weight_missing = false;    // 多解中存在词典权重缺失的候选
    std::string async_key;          // 请求标识（去重与过期校验用）
    std::vector<std::string> disambig_sources;  // 参与消歧的有序二字原词列表
};

// 整串匹配（兼容 v0.2 调用点）
FormulaMatchResult evaluate_formula(const FormulaSnapshot & snap,
                                    const FormulaEvalInput & in,
                                    SessionHost & host,
                                    AiBackend * ai);

// v0.3 片段级识别：在原始全拼输入中按合法音节边界定位完整公式片段（支持句首、句中、句末，允许未完成尾音）。
// prev_span_start/prev_span_end：上一次有效命中区间（有效时优先沿用）；prefix_ctx_resolver 可按前段原始编码提供前段文本供消歧使用。
struct FormulaSpanHint {
    bool valid = false;
    size_t start = 0;
    size_t end = 0;
};

struct FormulaSpanCandidate {
    size_t start = 0;
    size_t end = 0;
    std::string prefix_raw;
    std::string span_raw;
    std::string suffix_raw;
};

// 在原始输入内按合法全拼音节边界枚举候选公式区间（先验沿用 prev_hint，否则起点升序、同起点覆盖最长）
std::vector<FormulaSpanCandidate> find_valid_formula_spans(const FormulaSnapshot & snap,
                                                           std::string_view raw_input,
                                                           const FormulaSpanHint & prev_hint = {});

// v0.3 句内片段评估：按合法音节边界定位第一条有效命中的完整公式片段并消歧
FormulaMatchResult evaluate_formula_in_sentence(const FormulaSnapshot & snap,
                                                const FormulaEvalInput & in,
                                                const FormulaSpanHint & prev_hint,
                                                SessionHost & host,
                                                AiBackend * ai,
                                                const std::function<std::string(const std::string &)> & prefix_text_fn = nullptr);

}  // namespace suzu::logic
