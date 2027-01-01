#pragma once
// 设置字段表：三端设置应用列出的全部设置项、默认值与适用平台。只由 settings.cpp 包含（字段在它的匿名命名空间里）。
#include <string>
#include <string_view>

#include "logic/input_tools.h"
#include "logic/switch_key.h"
#include "session/code_schemes.h"
#include "settings/settings.h"

namespace suzu::input::settings {
namespace {

enum class Type { Bool, Int, Float, Key, Choice, Name };   // Choice：取值是选项下标（整数），设置页显示成下拉框。Name：取值是名字，有哪些由运行时给出

struct SettingVal {
    double num = 0;
    std::string str;
    bool is_str = false;
    static SettingVal from_num(double v) { return SettingVal{v, {}, false}; }
    static SettingVal from_str(std::string s) { return SettingVal{0, std::move(s), true}; }
};

struct Field {
    const char * group;
    const char * path;
    Type type;
    double min, max, step;
    double def;          // Bool 时 0 或 1
    const char * label;
    const char * help;
    bool safe = false;   // 开关类、改了不影响排序准确率：设置应用里放在不加锁的“输入功能”页
    const char * def_str = nullptr;  // Type::Key 默认值
    bool experimental = false;       // 实验功能：设置应用在卡片左侧加橙色标记
    const char * options = nullptr;      // Type::Choice 的选项文字，按下标用 | 分隔
    const char * option_help = nullptr;  // Type::Choice 各选项的说明，与 options 一一对应，设置页按当前选项显示
    const char * keys = nullptr;         // 输入工具的触发词示例，用 | 分隔，设置页画成键帽
};

// 输入工具：每个工具一个开关，默认打开
constexpr Field tool(const char * path, const char * label, const char * keys, const char * help) {
    return {"输入工具", path, Type::Bool, 0, 0, 0, 1, label, help, true, nullptr, false, nullptr, nullptr, keys};
}

// 最初与 suzu_settings.py 的 FIELDS 一致，之后新增的项只在这里（独立客户端的设置应用读这张表）。默认值取 rime-suzu 的 rime_ice.custom.yaml
// 与 Lua 里的默认值，只在用户目录还没有编译产物时使用
// 设置 API 的旧 fp 键是布尔值，保留它以兼容设置备份和音对部署判断。
// 文件中的 fp 始终是排序实际读取的数值，另存开关，避免调整扣分时改变拼写规则。
constexpr char kFuzzySwitch[] = "llm_rerank/unified/fp";
constexpr char kFuzzyPenalty[] = "suzu_ai/fuzzy_penalty";
constexpr char kFuzzyEnabledYaml[] = "suzu_fuzzy/enabled";
// 中英混输模式：0 关闭，1 仅大写开头，2 大小写。新装取本端默认值（Profile::mixed_mode_default）；升级前就在用的用户首次启动时写 2，保持原来的行为
constexpr char kMixedMode[] = "llm_rerank/mixed_mode";
// 双拼方案：0 全拼，1 起按 logic/shuangpin_schemes.h 的 kSchemes 顺序。选项文字须与 kSchemes 的 label 一致（单元测试核对）
constexpr char kShuangpinScheme[] = "suzu_shuangpin/scheme";
// 九键拼音：只在 Android，跟设备走、不随同步（九键是这台手机的键盘布局）。打开时设置补丁写九键拼写规则，优先于双拼方案
constexpr char kT9Enabled[] = "suzu_t9/enabled";
// 双拼时输入码显示实际按下的字母（如 ulp），不展开成全拼：打开时 translator/preedit_format 写成空列表
constexpr char kShuangpinRawPreedit[] = "suzu_shuangpin/raw_preedit";
// 每页候选数。Windows 外观页改它，由服务进程写进来；设置页、备份和同步都不列（外观是各设备自己的）
constexpr char kPageSize[] = "menu/page_size";
// 旧引擎的名次先验与模糊音扣分：新引擎的读音代价已算进基础分，这两项调了没有效果，不再列出，只保留读写以兼容旧设置
constexpr char kRankPrior[] = "llm_rerank/unified/alpha";
bool unlisted(const Field & f) { return f.path == kPageSize || f.path == kRankPrior || f.path == kFuzzyPenalty; }
const char * yaml_path(const Field & f) {
    if (f.path == kFuzzySwitch) return kFuzzyEnabledYaml;
    if (f.path == kFuzzyPenalty) return kFuzzySwitch;
    return f.path;
}

const Field kFields[] = {
    {"输入方案", kShuangpinScheme, Type::Choice, 0, 7, 1, 0, "拼音方式",
     "切换全拼与双拼，或更换双拼方案。", true, nullptr, false,
     "全拼|小鹤双拼|自然码双拼|微软双拼|搜狗双拼|智能 ABC 双拼|紫光双拼|拼音加加双拼",
     "按完整拼音输入。|每个音节按声母、韵母两个键。|每个音节按声母、韵母两个键。|每个音节按两个键，部分韵母用分号键。|"
     "每个音节按两个键，部分韵母用分号键。|每个音节按声母、韵母两个键。|每个音节按两个键，部分韵母用分号键。|每个音节按声母、韵母两个键。"},
    {"输入方案", kShuangpinRawPreedit, Type::Bool, 0, 0, 0, 0, "双拼显示按键字母",
     "输入码显示实际按下的字母，不展开成全拼。", true},
    {"输入方案", kT9Enabled, Type::Bool, 0, 0, 0, 0, "九键拼音",
     "中文键盘改用九宫格数字键，按全拼解码；26 键页仍可打全拼。打开或关闭后，需要重新部署才会生效。", true},
    {"输入方案", session::kCodeScheme, Type::Name, 0, 0, 0, 0, "形码方案", "按字形编码打字。", true},
    {"输入方案", session::kCodeMixed, Type::Bool, 0, 0, 0, 0, "形码拼音混输", "不按引导键，也能直接打拼音。", true},
    {"输入方案", session::kCodeWords, Type::Bool, 1, 0, 0, 0, "形码自动造词", "连着打的字词会记成新词，下次按词打。", true},
    {"输入方案", session::kCodeOrder, Type::Bool, 0, 0, 0, 0, "形码自动调频", "编码相同时，常选的字词排到前面。", true},
    {"模糊音", kFuzzySwitch, Type::Bool, 0, 0, 0, 0, "AI 模糊音增强",
     "识别下面选中的模糊音。", true},
    {"模糊音", "suzu_fuzzy/nl", Type::Bool, 0, 0, 0, 0, "n ↔ l",
     "开启 AI 模糊音增强后生效。", true},
    {"模糊音", "suzu_fuzzy/rl", Type::Bool, 0, 0, 0, 0, "r ↔ l",
     "开启 AI 模糊音增强后生效。", true},
    {"模糊音", "suzu_fuzzy/fh", Type::Bool, 0, 0, 0, 0, "f ↔ h",
     "开启 AI 模糊音增强后生效。", true},
    {"AI 排序", kFuzzyPenalty, Type::Float, 0, 10, 0.1, 3, "模糊音候选扣分",
     "默认 3。数值越小，模糊音候选越靠前。设为 0 只关闭扣分，保留模糊音匹配。"},
    {"AI 排序", "llm_rerank/unified/top_gate", Type::Float, 0, 10, 0.1, 1.5, "首位门控",
     "数值越大，AI 越倾向于保留原首选。0 为关闭。有上文且候选不超过 3 个字时改用短词首位门控。"},
    {"AI 排序", "llm_rerank/unified/short_gate", Type::Float, 0, 10, 0.1, 2.5, "短词首位门控",
     "有上文且候选不超过 3 个字时的首位门控。数值越大，AI 越倾向于保留原首选。0 为关闭。"},
    {"AI 排序", kRankPrior, Type::Float, 0, 2, 0.01, 0.05, "名次先验系数",
     "数值越大，候选排序越倾向于词库原有顺序。"},
    {"AI 排序", "llm_rerank/max_candidates", Type::Int, 2, 20, 1, 10, "词语重排候选数",
     "参与 AI 评分与重排的词语候选数量，不影响整句候选数量。"},
    {"AI 排序", "llm_rerank/unified/stick", Type::Float, 0, 5, 0.1, 1.5, "前缀稳定性",
     "数值越大，连续输入时首选候选的前段越稳定。0 为关闭。"},
    {"AI 排序", "llm_rerank/long_sentence_keep", Type::Int, 0, 10, 1, 2, "长句候选上限",
     "限制 6 字及以上整句候选的显示数量。0 为不限。"},
    // 统一排序读 unified/pg、unified/fb；llm_rerank/pair_gamma、freq_beta 是旧排序的键，统一排序不读
    {"个人习惯", "llm_rerank/unified/pg", Type::Float, 0, 5, 0.1, 1.5, "个人词对系数",
     "数值越大，常用的前后词搭配越靠前。0 为关闭。"},
    {"个人习惯", "llm_rerank/unified/fb", Type::Float, 0, 5, 0.1, 0, "词频系数",
     "数值越大，本次会话中使用过的词语越容易排在前面。0 为关闭。"},
    {"个人习惯", "suzu_personal/phrases", Type::Bool, 0, 0, 0, 1, "动态个人词汇系统",
     "自动记住常连着打的词，仅存本机。", true},
    {"个人习惯", "suzu_personal/recent", Type::Bool, 0, 0, 0, 1, "最近使用优先",
     "关闭后不再记录最近用过的词。", true},
    {"个人习惯", "suzu_personal/pairs", Type::Bool, 0, 0, 0, 1, "个人词对",
     "常用的前后词搭配再次出现时排得更靠前。关闭后不再记录新的搭配。", true},
    {"个人习惯", "suzu_personal/corr", Type::Bool, 0, 0, 0, 1, "纠错记忆",
     "前一个词和拼音相同时，优先显示你上次选过的词。", true},
    {"最近用过的词", "recent_boost_filter/idx", Type::Int, 2, 9, 1, 2, "提升到第几位",
     "最近用过的词提升到的位置。首位留给词库和 AI 排序。"},
    {"最近用过的词", "recent_boost_filter/window_hours", Type::Int, 1, 720, 1, 72, "时间窗口（小时）",
     "多少小时内用过的词算作最近用过。"},
    {"最近用过的词", "recent_boost_filter/max_boost", Type::Int, 0, 5, 1, 2, "最多提升几个词",
     "每次最多提升的词数。0 为不提升。"},
    {"最近用过的词", "recent_boost_filter/min_pair", Type::Float, 0, 10, 0.1, 1.5, "词对提升阈值",
     "词对计数达到该值才提升。重复出现约两次可达 1.5。"},
    {"最近用过的词", "recent_boost_filter/undo_seconds", Type::Int, 0, 10, 1, 10, "退格撤回时限（秒）",
     "上屏后在指定时间内删掉的词不算用过，连着删几个都一样。0 为关闭。"},
    {"输入编辑", "suzu_fix/cursor_swap", Type::Bool, 0, 0, 0, 1, "光标换词",
     "移动光标至已输入的文字，结合语境提供同音替换候选。", true},
    {"输入编辑", "suzu_fix/hint", Type::Bool, 0, 0, 0, 1, "选错修正提示",
     "上屏后停顿片刻，工具栏提示“A → B”，点按才替换。", true},
    {"输入编辑", "suzu_fix/hint_pause", Type::Float, 0.5, 5, 0.5, 1.5, "修正提示停顿（秒）",
     "上屏后停顿多久显示提示。", true},
    {"输入编辑", "suzu_fix/predict", Type::Bool, 0, 0, 0, 1, "联想",
     "上屏后在候选栏推荐接下来可能输入的词，点按即可上屏。", true, nullptr, true},
    {"输入编辑", "llm_rerank/typo", Type::Bool, 0, 0, 0, 1, "误触纠错",
     "按到相邻键或字母打反时，结合语境给出纠正。", true},
    {"中英混输", kMixedMode, Type::Choice, 0, 2, 1, 1, "混输模式", "", true, nullptr, false, "关闭|仅大写开头|大小写",
     "关闭：不识别拼音中混入的英文单词。|仅大写开头：识别以大写字母开头的英文单词，如 Claude。|"
     "大小写：识别大小写英文单词，如 Claude、bug，偶尔可能将拼音误识别为英文。"},
    // 只作用于小写混输：混输模式不是“大小写”时设置页置灰，说明不提这一点
    {"中英混输", "llm_rerank/mixed_ambiguous", Type::Bool, 0, 0, 0, 0, "增强英文识别",
     "识别容易与拼音混淆的英文单词，可能增加输入延迟。", true},
    {"AI 重排", "llm_rerank/generate", Type::Bool, 0, 0, 0, 1, "AI 候选生成",
     "输入简拼时，补充候选里没有的词。", true},
    {"AI 重排", "llm_rerank/lattice_async", Type::Bool, 0, 0, 0, 1, "长句异步补刷",
     "长句候选来不及显示时，稍后自动补上。", true},
    {"AI 重排", "suzu_ai/crash_breaker", Type::Bool, 0, 0, 0, 0, "崩溃保护",
     "AI 重排开启时，输入法连续崩溃 3 次就停用 AI 重排，直到在菜单里手动恢复。", true},
    // 只有编入 GPU 后端的构建才列出；设备不满足要求时说明由 c_api 换掉（见 DeviceAvailability）
    {"AI 重排", kHwAccelPath, Type::Bool, 0, 0, 0, 0, "GPU 加速",
     "AI 排序延迟最多降低约 50%，会占用部分显存。",
     true},
    {"候选显示", "emoji_defer_filter/min_position", Type::Int, 0, 20, 1, 5, "Emoji 推迟位置",
     "排在几个文字候选之后。0 为不调整。", true},
    {"候选显示", "llm_rerank/sentence_keep", Type::Int, 0, 10, 1, 2, "整句候选上限",
     "不分字数。0 为不限。", true},
    {"候选显示", "emoji_defer_filter/max_count", Type::Int, 0, 20, 1, 0, "Emoji 数量上限",
     "0 为不限。自定义表情不受影响。", true},
    {"快捷键", "key_binder/drop_cand", Type::Key, 0, 0, 0, 0, "删词",
     "高亮的候选以后不再出现。", true, "Control+d"},
    {"快捷键", "key_binder/hide_cand", Type::Key, 0, 0, 0, 0, "隐藏",
     "高亮的候选在这个拼音下不再出现，其他拼音照常。", true, "Control+x"},
    {"快捷键", "key_binder/turn_down_cand", Type::Key, 0, 0, 0, 0, "候选词降频",
     "将指定候选词降至第 4 位或更后。", true, "Control+j"},
    {"快捷键", "key_binder/pin_cand", Type::Key, 0, 0, 0, 0, "置顶",
     "高亮的候选在这个拼音下固定为首选，AI 排序不再改动；再按一次取消。", true, "Control+t"},
    // 雾凇的 editor 把 Control+Delete 绑到 delete_candidate；改了键时由 core/session/pipeline_session.cpp 按新键处理
    {"快捷键", "key_binder/delete_candidate", Type::Key, 0, 0, 0, 0, "删除学到的词",
     "从用户词库删除高亮的候选，或降低它的词频。", true, "Control+Delete"},
    {"快捷键", "key_binder/select_first_character", Type::Key, 0, 0, 0, 0, "以词定字（首字）",
     "上屏高亮候选的第一个字。", true, "bracketleft"},
    {"快捷键", "key_binder/select_last_character", Type::Key, 0, 0, 0, 0, "以词定字（末字）",
     "上屏高亮候选的最后一个字。", true, "bracketright"},
    // 以下随时可按（不输入时也生效），由输入引擎的按键入口处理
    {"快捷键", logic::kSwitchKeyPath, Type::Key, 0, 0, 0, 0, "中英切换",
     "输入中切换会把已打的字母上屏。可以录制单独的 Shift 或 Ctrl，也可以录制组合键或 F 键。单独的键短按才切换。", true, logic::kSwitchKeyDefault},
    {"快捷键", "key_binder/toggle_ascii_punct", Type::Key, 0, 0, 0, 0, "中英标点",
     "", true, "Control+Shift+3"},
    {"快捷键", "key_binder/toggle_full_shape", Type::Key, 0, 0, 0, 0, "全半角切换",
     "", true, ""},
    {"快捷键", "key_binder/toggle_traditionalization", Type::Key, 0, 0, 0, 0, "简繁切换",
     "", true, "Control+Shift+4"},
    {"快捷键", "key_binder/toggle_ai_rerank", Type::Key, 0, 0, 0, 0, "AI 排序开关",
     "只对当前输入框临时开关 AI 排序。", true, "Control+Shift+5"},
    tool(logic::tools::kDate, "日期与时间", "rq|sj|xq|dt|ts",
         "日期、时间、星期、ISO 8601 时间、时间戳。rqzh 为中文日期，rqen 为英文日期。双拼用 date、time 等全词。"),
    tool(logic::tools::kLunar, "农历", "nl", "今天的农历。双拼用 lunar。"),
    tool(logic::tools::kToLunar, "公历转农历", "N20261207", "N 后接 8 位日期。"),
    tool(logic::tools::kCalculator, "计算器", "cC1+2*3", "cC 后接算式。"),
    tool(logic::tools::kAmount, "金额大写", "R1234.5", "R 后接数字，给出数字与金额的大小写。"),
    tool(logic::tools::kUnicode, "Unicode", "U62fc", "U 后接十六进制码位。"),
    tool(logic::tools::kUuid, "UUID", "uuid", "随机生成一个 UUID。"),
    tool(logic::tools::kSymbols, "符号", "v1|vjt", "v 后接数字或拼音缩写，例如 vjt 是箭头。双拼用大写 V。"),
    tool(logic::tools::kParts, "部件拆字", "uUmumu", "uU 后接各部件的拼音，例如 uUmumu 的候选里有“林”和“相”。"),
    tool(logic::tools::kPartsFilter, "部件辅码", "lin`m", "拼音后加 ` 和部件拼音的首字母，筛出含这个部件的字。"),
    {"候选栏", kPageSize, Type::Int, 3, 9, 1, 5, "每页候选数", "", true},
};

// 只在一端有的功能：快捷键、崩溃保护、GPU 加速只在桌面端；中英混输在手机上不方便按 Shift，Android 固定关闭、不列出；
// 选错修正提示是 Android 工具栏的功能，联想目前只在 Android 候选栏
enum class Platform { All, Desktop, Android };
Platform field_platform(const Field & f) {
    const std::string_view p(f.path);
    if (p.rfind("key_binder/", 0) == 0 || p == "suzu_ai/crash_breaker" || p == kHwAccelPath || p == kMixedMode ||
        p == "llm_rerank/mixed_ambiguous")
        return Platform::Desktop;
    if (p.rfind("suzu_fix/hint", 0) == 0 || p == "suzu_fix/predict" || p == kT9Enabled) return Platform::Android;
    return Platform::All;
}
bool on_platform(const Field & f, const Profile & p) {
    const Platform at = field_platform(f);
    return at == Platform::All || (at == Platform::Android) == p.android;
}

}  // namespace
}  // namespace suzu::input::settings
