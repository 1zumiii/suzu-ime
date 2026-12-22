# SPDX-FileCopyrightText: 2015 - 2024 Rime community
# SPDX-FileCopyrightText: 2026 1zumiii
#
# SPDX-License-Identifier: GPL-3.0-or-later

# librime_jni.so：输入引擎（core/ 与 input-core/src/mobile）、AI 推理的客户端、设备同步与设置的 JNI 入口。
# 源码都在本仓库，不需要子模块。推理核心在另外的进程里，见 build_apk.sh
cmake_minimum_required(VERSION 3.20)

project(trime VERSION 3.0.0 LANGUAGES C CXX)

# for reproducible build
add_link_options("LINKER:--hash-style=both,--build-id=none")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(librime_jni)
