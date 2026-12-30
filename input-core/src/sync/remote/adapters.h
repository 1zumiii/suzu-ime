// 能用的远端服务，三端共用。新写的适配器登记在 adapters.cpp
#pragma once

#include <string>
#include <vector>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote {

const std::vector<Adapter> & adapters();
const Adapter * find_adapter(const std::string & id);

}  // namespace suzu::input::sync::remote
