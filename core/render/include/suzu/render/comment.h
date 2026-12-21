#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace suzu::render {

struct CommentParts {
  std::string text;   // 拼音等普通注释文字（UTF-8）
  std::string marks;  // 推理标识（◇、◈、❖ 及自定义标志，含紧随的 U+FE0E，UTF-8）
};

// 按外观开关将候选注释拆为普通文字与推理标识：
// - show_text=false 时去掉拼音等文字
// - show_badge=false 时去掉 ◇、◈、❖ 及 custom_marks（连同紧随的 U+FE0E 一起分走）
CommentParts SplitCommentUtf8(std::string_view comment,
                              bool show_text,
                              bool show_badge,
                              const std::vector<std::string>& custom_marks = {});

}  // namespace suzu::render
