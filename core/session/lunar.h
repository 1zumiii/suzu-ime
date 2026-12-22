// 公历转农历。date 为 YYYYMMDD，1901～2100 年
#pragma once
#include <optional>
#include <string>

namespace suzu::session {

// “干支年-农历月-农历日-星期-生肖[-节气]”，与农历翻译器读的格式相同；日期无效或超出范围时为空
std::optional<std::string> lunar_info(const std::string & date);

}  // namespace suzu::session
