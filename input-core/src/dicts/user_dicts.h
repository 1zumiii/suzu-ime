// 用户导入词库（ime-151）：把外部词库文件转成内部格式，合并成一个 Rime pack，并负责安装、验证、切换与回滚。
//
// 目录（都在用户目录里，跨版本保留）：
//   suzu_dicts/<id>/manifest.txt   名称、来源格式、定位（supplement 补充 / common 常用）、条数
//   suzu_dicts/<id>/entries.tsv    规范化后的全部词条：词、读音、来源权重、读音来源、置信度、能力限制标记。
//                                  原始词条不因引擎能力不足而删除，只在生成 Rime 或 AI 产物时跳过
//   suzu_dicts/enabled.txt         启用的 id，一行一个（Rime 与 AI 共用的唯一启用状态）
//   suzu_dicts/staging/<token>/    预览阶段的解析结果，确认导入后移成 suzu_dicts/<id>/
//   suzu_dicts/next.dict.yaml/.txt 按启用状态合并出的下一份词库（设置 App 写）
//   suzu_dicts/pending.txt         已装上、等 Rime 部署后验证的那一份（输入法进程写）
//   suzu_dicts/active.txt          验证通过、正在生效的那一份；AI 候选生成只认它
//   suzu_dicts/status.txt          最近一次构建的结果
//   suzu_dicts.yaml                方案补丁：translator/packs 指向生效的合并词库
//   suzu_ud_<代号>.dict.yaml        合并词库。每次构建换一个代号，旧产物在新产物验证通过前不动
//
// 外部文件只读词条正文：不认 YAML 里的 import_tables、路径和其他配置（只用 columns 确定列序）。
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "suzu_core.h"

namespace suzu::input::dicts {

// 主词典名（不含 .dict.yaml），默认 rime_ice。安卓的方案与主词典都叫 suzu，启动时先设好再调用其他函数
void set_main_dict(const std::string & name);
const std::string & main_dict();
// 内置附加词库（mode=source）的原权重按白霜的量级写。安卓能换用别的词库包，由调用方给出换算节点
// [[白霜权重, 本包权重], ...]：白霜权重严格递增，本包权重不减，2～64 个点。空或格式不对 = 不换算
void set_source_weight_map(const std::vector<std::pair<double, double>> & points);

// ---------------------------------------------------------------- 设置 App 侧（不需要 Rime）

// 解析文件并暂存，返回报告 JSON（含 token，确认导入时用）
SuzuStatus preview(const std::string & user_dir, const std::string & shared_dir, const std::string & file_path,
                   std::string * out_json);
// 确认导入。options 是一层 JSON：name、mode（supplement/common）、enabled（默认 true）
SuzuStatus commit(const std::string & user_dir, const std::string & shared_dir, const std::string & token,
                  const std::string & options_json, std::string * out_json);
// 已导入的词库、启用状态与最近一次构建结果
SuzuStatus list(const std::string & user_dir, std::string * out_json);
// 修改一个词库：{"enabled": bool, "mode": "...", "name": "...", "delete": true}
SuzuStatus update(const std::string & user_dir, const std::string & shared_dir, const std::string & id,
                  const std::string & changes_json, std::string * out_json);
// 查看词条：scope 是 id 或 "staging/<token>"；filter 为 low（待确认读音）、limited（有能力限制）或 all；
// query 非空时只留词或读音（不计空格）里包含它的
SuzuStatus entries(const std::string & user_dir, const std::string & scope, const std::string & filter,
                   const std::string & query, int offset, int limit, std::string * out_json);
// 修正一条词的读音，修正后不再算待确认。新读音必须由主词库认识的音节组成。
// 不重新合并：改完一批后调用 update(id, "{}") 合并一次
SuzuStatus set_reading(const std::string & user_dir, const std::string & shared_dir, const std::string & scope,
                       const std::string & word, const std::string & old_reading, const std::string & new_reading,
                       std::string * out_json);
// 按启用状态重新合并出 next.*（以上修改类函数内部已调用）
SuzuStatus compose(const std::string & user_dir, const std::string & shared_dir, std::string * err);

// ---------------------------------------------------------------- 输入法进程侧（部署前后调用）

struct Pending {
    int64_t gen = 0;
    std::string pack;                  // 空 = 不挂合并词库
    std::string prev_pack;
    std::string signature;
    int64_t entries = 0;
    int64_t user_entries = -1;         // 其中来自外部导入（非内置附加词库）的条数；-1 = 旧记录没有
    int64_t started_ms = 0;
    std::vector<std::pair<std::string, std::string>> samples;   // 词、全拼（无空格），用来验证能否查到
};

// 上次构建中途退出留下的 pending：恢复补丁、删掉未验证的产物。返回是否做了恢复
bool recover(const std::string & user_dir);
// next 与 active 不同时装上新的一份并写补丁，返回 true（随后要部署并验证）
bool install_next(const std::string & user_dir, Pending * out);
bool read_pending(const std::string & user_dir, Pending * out);
// 产物检查：本次代号的 table.bin 存在、不早于本次构建开始、非空
bool check_artifact(const std::string & user_dir, const Pending & p, std::string * why);
// 验证通过：切换 active，删旧代号的产物
void commit_pending(const std::string & user_dir);
// 验证失败：补丁指回旧代号，删新产物，记录原因。返回补丁是否变了（变了要重新部署）
bool rollback_pending(const std::string & user_dir, const std::string & reason);
// 忘掉“这一份验证失败过”，下次部署前重新装上再试。应用升级后调用（失败可能来自旧版的方案或打包问题）
void forget_failure(const std::string & user_dir);

// ---------------------------------------------------------------- 供单元测试

struct ParsedEntry {
    std::string word;
    std::string reading;     // 空格分隔的音节；空 = 没有读音
    int64_t weight = -1;     // 来源权重；-1 = 没有
};
struct ParseResult {
    std::string format;      // rime_yaml / txt / scel
    std::string title;       // SCEL 自带的词库名
    std::vector<ParsedEntry> entries;
    int64_t bad_lines = 0;
    std::string error;       // 非空 = 整个文件无法解析
};
ParseResult parse_bytes(const std::string & bytes, const std::string & file_name);
std::string normalize_reading(const std::string & raw);   // 小写、ü→v、分隔符统一为空格；含非法字符返回空
// 按 set_source_weight_map 换算一个原权重：节点之间按 ln(1+w) 线性插值，两端取端点值；结果至少为 1（原值为 0 时仍为 0）
int64_t scale_source_weight(int64_t w);

}  // namespace suzu::input::dicts
