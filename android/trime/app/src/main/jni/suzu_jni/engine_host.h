// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

#include "mobile/host.h"

// 正在运行的输入引擎，停着时为空。定义在 engine_jni.cc
std::shared_ptr<suzu::input::mobile::Host> engine_host();
