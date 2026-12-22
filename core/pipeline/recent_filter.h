// “最近使用”过滤器：位于置顶、长词等工具之前，为 AI 重排留下名次提示（RankHints），并按旧规则重排前 scan 个候选。
#pragma once
#include <memory>

#include "logic/host.h"
#include "logic/recent_words.h"
#include "logic/shared.h"
#include "pipeline/stage.h"

namespace suzu::pipeline {

logic::RecentConfig read_recent_config(const logic::ConfigReader & sc);   // recent_boost_filter 一节

// host、st、rw 归会话所有，过滤器活着时一直有效。设置热更新时自动更新 rw 的配置
std::unique_ptr<Filter> make_recent_filter(logic::SessionHost & host, logic::SessionState & st, logic::RecentWords & rw);

}  // namespace suzu::pipeline
