# 按键契约测试：TIP 的吞键预测对照真实 Rime 核心（见 key_contract_test.cpp）。
# 需要已构建的 rime_llm.dll 与随包的共享数据，两个都给了才注册进 ctest：
#   -DSUZU_KEY_CONTRACT_CORE_DIR=<rime_llm.dll 所在目录>
#   -DSUZU_KEY_CONTRACT_SHARE_DIR=<共享数据目录（含 default.yaml）>
set(SUZU_KEY_CONTRACT_CORE_DIR "" CACHE PATH "按键契约测试用的 rime_llm.dll 目录")
set(SUZU_KEY_CONTRACT_SHARE_DIR "" CACHE PATH "按键契约测试用的共享数据目录")

set(_srv "${CMAKE_CURRENT_SOURCE_DIR}/../../SuzuServer")
set(_tip "${CMAKE_CURRENT_SOURCE_DIR}/../../SuzuTIP")

add_executable(suzu_win_key_contract_test
  key_contract_test.cpp
  ../../../input-core/src/util/json_lite.cpp
  ${_srv}/src/appearance_store.cpp
  ${_srv}/src/core_bridge.cpp
  ${_tip}/src/key_flow.cpp
  ${_tip}/src/key_translator.cpp
  # 进程代码页设为 UTF-8：核心与 llama.cpp 用窄字符路径
  ../../../input-core/cmake/utf8_codepage.manifest
)
target_compile_features(suzu_win_key_contract_test PRIVATE cxx_std_17)
target_include_directories(suzu_win_key_contract_test
  PRIVATE
    "${_srv}/src"
    "${_tip}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../input-core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../input-core/src"
)
target_link_libraries(suzu_win_key_contract_test
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
    suzu_render_core
    user32
)
if(MSVC)
  target_compile_options(suzu_win_key_contract_test PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

if(SUZU_KEY_CONTRACT_CORE_DIR AND SUZU_KEY_CONTRACT_SHARE_DIR)
  add_test(NAME suzu_win_key_contract_test
           COMMAND suzu_win_key_contract_test
                   "${SUZU_KEY_CONTRACT_CORE_DIR}"
                   "${SUZU_KEY_CONTRACT_SHARE_DIR}"
                   "${CMAKE_CURRENT_BINARY_DIR}/key-contract-work")
endif()
