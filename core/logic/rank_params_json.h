// 排序参数写进回放记录的样子。base 为 false 时（基于 Rime 的核心）不写基础分和英文词那几项
#pragma once

#include "logic/json.h"
#include "logic/rank_unified.h"

namespace suzu::logic {

inline JValue params_json(const UnifiedParams & p, bool base) {
    JValue o = JValue::object();
    for (const auto & f : UnifiedParams::fields()) {
        const std::string name = f.name;
        if (base || name == "beta" || (name[0] != 'b' && name != "pw" && name != "lk" && name != "lc" && name != "lu")) o.set(name, JValue::number(p.*f.at));
    }
    return o;
}

}  // namespace suzu::logic
