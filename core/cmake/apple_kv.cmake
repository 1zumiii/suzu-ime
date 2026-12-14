# 仅替换 b11632 初次分配 KV 时的清零操作，保留运行时清理路径。
set(_kv_src "${SUZU_LLAMA_DIR}/src/llama-kv-cache.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_kv_src}")
file(READ "${_kv_src}" _kv)
string(REPLACE "\r\n" "\n" _kv "${_kv}")
string(SHA256 _kv_hash "${_kv}")
if(NOT _kv_hash STREQUAL "309da74fb5710a2eb96207a1b2dae8e2d468d650d0bbda4e42424096ffccc9cc")
  message(WARNING "llama-kv-cache.cpp 与 b11632 不符，使用上游 KV 初始化")
  return()
endif()
set(_kv_header "${CMAKE_CURRENT_LIST_DIR}/../third_party/llama.cpp/suzu_zero.h")
string(REPLACE "ggml_backend_buffer_clear(buf, 0);"
  "if (buft != ggml_backend_cpu_buffer_type() || hparams.no_alloc ||
            !suzu_zero_pages(ggml_backend_buffer_get_base(buf), ggml_backend_buffer_get_size(buf))) {
            ggml_backend_buffer_clear(buf, 0);
        }" _kv "${_kv}")
set(_generated_kv "${CMAKE_CURRENT_BINARY_DIR}/suzu_kv.cpp")
file(CONFIGURE OUTPUT "${_generated_kv}" CONTENT "#include \"${_kv_header}\"\n@_kv@" @ONLY)
get_target_property(_kv_sources llama SOURCES)
list(FILTER _kv_sources EXCLUDE REGEX "(^|/)llama-kv-cache\\.cpp$")
set_property(TARGET llama PROPERTY SOURCES "${_kv_sources};${_generated_kv}")
unset(_kv)
