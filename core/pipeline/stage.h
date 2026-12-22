// Suzu 自己的候选管线：工具（原雾凇等方案里的 lua_processor / lua_translator / lua_filter）原生实现的接口。
//
// 数据流（控制反转后，input-core 主导）：
//   Rime 翻译与 C++ 过滤器 → suzu_tap（只记录） → [Filter 链] → Suzu 统一排序（core/logic） → 候选窗
//   Translator 的输出与 Rime 候选一起进入 Filter 链（位置由 Translator::order 决定）
//
// 效率约束（硬性，评审时逐条核对）：
//   1. 惰性、有界：管线按需拉候选（够当前页加少量预读就停），翻页时接着拉，同一输入不从头重跑。
//      Filter 只能缓存有限个候选（cap() 给出上限），不允许“先把上游全部拉完再处理”。
//   2. 单次遍历：每个候选只经过每个 Filter 一次，Filter 之间用 push 直接传递（移动，不复制）。
//   3. 热路径不分配、不用正则、不线性查表：配置与数据文件在 configure()/load 时一次建好
//      （哈希表、排序数组、前缀表），按键时只查表；需要的临时缓冲放成员里复用。
//   4. Translator 先过 accepts()：只看输入首字符或前缀，O(1) 判断，不匹配时零开销。
//   5. 不依赖 librime、Lua、推理核心；只通过 ToolHost 访问会话（选项、配置、用户目录、反查、上屏记录）。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "logic/candidate.h"
#include "logic/host.h"

namespace suzu::pipeline {

using logic::Cand;

// 候选来源。Rime 的 simplifier（emoji、简繁）派生出的候选在 tap 处标成 Derived，
// genuine 记原候选的文字（与 text 相同时为空）。方案原来要求“置顶 > Emoji > 简繁”“长词优先 > Emoji”，
// 现在工具排在 Rime 过滤器之后，所以按 genuine 判断，派生候选跟随它的原候选，不单独参与提升。
enum class Origin : uint8_t { Rime, Derived, Tool, Suzu };

struct Item {
    Cand cand;
    Origin origin = Origin::Rime;
    std::string genuine;      // 派生候选的原文字；其他为空
    const std::string & base_text() const { return genuine.empty() ? cand.text : genuine; }
};

// 一次按键的输入视图。input 是 Rime 的原始输入（含空格与分隔符），由管线在按键时算一次，工具不要自己再做 gsub。
struct InputView {
    std::string_view input;          // ctx.input
    std::string_view input_compact;  // 去掉空格后的 input
    uint32_t config_gen = 0;         // 配置代数：热更新（ime-133）后加一，工具据此判断要不要重建表
    std::string_view segment = {};   // 正在选的这一段，不含前面已选的；宿主不提供时为空，按整段输入处理
    std::string_view segment_or_input() const { return segment.empty() ? input_compact : segment; }
};

// 工具看到的会话：logic::SessionHost 的子集，加上处理器需要的动作。
class ToolHost {
public:
    virtual ~ToolHost() = default;
    virtual logic::SessionHost & session() = 0;          // 选项、配置、反查、上屏记录、用户目录
    // 处理器动作（只有 Processor 用）
    virtual void commit_text(std::string_view text) = 0;  // 直接上屏
    virtual void set_input(std::string_view input) = 0;   // 改写组合中的输入
    virtual void clear_composition() = 0;
    // 处理器改了工具数据（例如冷词降频删词）后调用：丢掉当前输入的过滤链，下次取候选时从头重跑
    virtual void refresh() = 0;
    // 当前高亮候选（经过整条管线之后的最终列表）；没有时返回 nullptr
    virtual const Item * highlighted() const = 0;
    // 组合第一段是否带某个标签（例如 punctuator 暂存数字后的分隔符时打的 punct_number）
    virtual bool first_segment_has_tag(std::string_view tag) const { (void)tag; return false; }
    // 把一个按键送进整条按键流程（Suzu 的处理器、工具处理器、Rime），相当于 Lua 的 engine:process_key
    virtual void send_key(int keycode, int mask) { (void)keycode; (void)mask; }
};

// ------------------------------------------------------------------ Filter
// 一个输入一条链：输入变化时 reset()，然后上游逐个 push()，上游没有了 flush()。
// 翻页时管线在同一条链上继续 push，状态必须能续上。
class Sink {
public:
    virtual ~Sink() = default;
    virtual void push(Item && it) = 0;
};

class Filter {
public:
    virtual ~Filter() = default;
    virtual const char * name() const = 0;
    // 从方案配置建表；配置代数变了会再调一次。在这里读文件、建哈希表
    virtual void configure(ToolHost & host) = 0;
    // 本次输入是否参与；不参与时管线直接把候选传给下游，不调用 push
    virtual bool active(const InputView & in) { (void)in; return true; }
    virtual void reset(const InputView & in) = 0;
    virtual void push(Item && it, Sink & out) = 0;
    virtual void flush(Sink & out) = 0;
    // 最多同时缓存多少个候选（例如长词优先 50、冷词 180）；管线据此决定预读量
    virtual int cap() const = 0;
};

// ------------------------------------------------------------------ Translator
class Translator {
public:
    virtual ~Translator() = default;
    virtual const char * name() const = 0;
    virtual void configure(ToolHost & host) = 0;
    // O(1) 判断：只看前缀或首字符。返回 false 时不调用 translate
    virtual bool accepts(const InputView & in) const = 0;
    // 产出候选（start/end 用字节位置，与 Rime 一致）。Origin 填 Tool
    virtual void translate(const InputView & in, std::vector<Item> & out) = 0;
    // 在 Rime 候选流里的位置：0 表示排在最前；n 表示在第 n 个 Rime 候选之后
    virtual int order() const { return 0; }
};

// ------------------------------------------------------------------ Processor
struct KeyEvent {
    int keycode = 0;      // X11 keysym，与 Rime 一致
    int mask = 0;         // Rime 的 modifier mask
    bool release() const { return (mask & (1 << 30)) != 0; }
};

enum class KeyResult : uint8_t { Noop, Accepted, Rejected };

class Processor {
public:
    virtual ~Processor() = default;
    virtual const char * name() const = 0;
    virtual void configure(ToolHost & host) = 0;
    // 在 Rime 处理按键之前调用。Noop 表示交给下一个处理器和 Rime
    virtual KeyResult process(const KeyEvent & key, const InputView & in, ToolHost & host) = 0;
    // 拼写途中 process 此刻会收下的键（highlighted：有没有高亮候选），供宿主预判
    virtual void keys(bool highlighted, std::vector<KeyEvent> & out) const { (void)highlighted; (void)out; }
    // 前端的显式动作（如手机候选长按菜单的“置顶”），作用于高亮候选。不认识的动作返回 Noop
    virtual KeyResult action(std::string_view name, const InputView & in, ToolHost & host) {
        (void)name; (void)in; (void)host;
        return KeyResult::Noop;
    }
};

}  // namespace suzu::pipeline

// ------------------------------------------------------------------ 注册
// 工具按名字创建，名字沿用原 Lua 组件名（cold_word_drop、long_word_filter、date_translator……）。
// 方案配置里列出启用的工具与顺序（取代 engine/*/lua_*，键名由管线定）。不认识的名字返回 nullptr。
// 实现在 core/addons（suzu_addons 库）。
namespace suzu::addons {
std::unique_ptr<pipeline::Filter> make_filter(std::string_view name);
std::unique_ptr<pipeline::Translator> make_translator(std::string_view name);
std::unique_ptr<pipeline::Processor> make_processor(std::string_view name);
}  // namespace suzu::addons
