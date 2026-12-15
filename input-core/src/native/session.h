// 原生候选管线（ime-137 控制反转）：input-core 主导一个 Rime 会话的按键路由、候选排序、选择与翻页。
//
// 每次按键：
//   1. 先跑 Suzu 的处理器（RerankProcessor、AppContext），它们接受或拒绝的键不再交给 Rime。
//   2. 有候选时拦截选择、翻页、移动高亮的键，在 Suzu 的顺序上处理，选中 Rime 原有的候选时用它在 Rime 菜单里的
//      下标交还 Rime 去选（Rime 照常推进组合、学习用户词）；Suzu 生成的候选由这里上屏。
//   3. 其余键交给 Rime 之前，先把 Rime 的高亮同步到 Suzu 当前高亮的候选（以词定字、删词等处理器作用于高亮候选）。
//   4. Rime 重新翻译（Menu 换了）后重跑：Rime 菜单 → 工具过滤器 → 最近使用 → AI 重排。不换 Menu 时沿用上次的结果。
//
// 候选按需拉取：先拉够 AI 重排要看的前段（scan_limit），之后翻页才接着拉，经 keep_tail 过滤。
// 所有方法都要在持有 rime_mu 时调用。
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "rime/snapshot_builder.h"

namespace suzu::input::native {

// 宿主快照来自任意线程。公式上文由上屏钩子和下一键负责预热，避免原文冲掉语义缓存。
bool can_prepare_raw_context();

class NativeSession {
public:
    static std::unique_ptr<NativeSession> create(uintptr_t rime_id);
    ~NativeSession();

    uintptr_t rime_id() const;

    // 按键在交给 Rime 之前。返回值：有值表示按键已在这里处理完（值为 handled），不要再交给 Rime
    std::optional<bool> before_key(int keycode, int modifiers);
    // Rime 处理过按键或命令之后：Menu 换了就重跑管线
    void after_rime();

    // 前端的显式动作（下标是当前页内的位置）
    bool select_on_page(size_t index);
    bool highlight_on_page(size_t index);
    bool change_page(bool backward);
    bool forget_on_page(size_t index);
    // 宿主里发生了组字之外的编辑（SuzuHostEdit），见 SUZU_CMD_HOST_EDIT
    void host_edit(int kind, int count);
    // 补刷前的检查：组合没被动过（第一页、高亮第一个）
    bool untouched() const;
    // 当前组字代次：每次进入新组字递增，供 Android 补刷核验防止同码重输复用旧结果
    uint64_t compose_generation() const;

    // 按整张列表的下标操作（Android 的候选栏不分页，一次显示一长串）
    struct Candidate {
        std::string text;
        std::string comment;
    };
    bool select_at(size_t index);
    bool forget_at(size_t index);
    // 对候选执行方案工具的动作：pin（置顶，已置顶时取消）、hide（隐藏）、reduce（降频），与对应快捷键相同
    bool act_at(size_t index, const std::string & action);
    // 从 start 起最多 limit 个候选，按需向上游拉取；返回少于 limit 个表示已经到底
    std::vector<Candidate> candidates(size_t start, size_t limit);
    size_t highlighted() const;
    // 这一次组合的候选由 Suzu 接管（有菜单）。没有菜单时（例如英文直通）沿用 Rime 自己的输出
    bool active() const;

    // 用 Suzu 的列表覆盖快照里的候选、页码、高亮，补上 Suzu 自己上屏的文字
    void fill_snapshot(SnapshotData & d);

private:
    struct Impl;
    explicit NativeSession(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// 注册过渡期的原生 Rime 组件（suzu_native_slot），在 Rime 初始化之后、创建会话之前调用
void register_rime_components();

// 进程内初始化一次（推理后端、日志目录）。user_dir 为 Rime 用户目录
void native_global_init(const std::string & user_dir);

}  // namespace suzu::input::native
