#pragma once

#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace suzu::win {

// 方案里改过的 AI 标记文字（llm_rerank/badge、badge2），UTF-8。核心队列在部署后写入，各候选窗绘制时读取。
// 默认的 ◇◈❖ 按字符就能认出来，不放在这里。
class CustomMarks {
 public:
  static void Set(std::vector<std::string> marks) {
    State& s = Get();
    std::lock_guard<std::mutex> lock(s.mu);
    s.marks = std::move(marks);
  }
  static std::vector<std::string> Read() {
    State& s = Get();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.marks;
  }
  // 只由默认标记组成，不用当作自定义的
  static bool BuiltIn(const std::string& mark) {
    for (size_t i = 0; i < mark.size(); i += 3) {
      const std::string c = mark.substr(i, 3);
      if (c != "\xE2\x97\x87" && c != "\xE2\x97\x88" && c != "\xE2\x9D\x96" && c != "\xEF\xB8\x8E") return false;
    }
    return true;
  }

 private:
  struct State {
    std::mutex mu;
    std::vector<std::string> marks;
  };
  static State& Get() {
    static State state;
    return state;
  }
};

}  // namespace suzu::win
