# 仅替换 b11632 初次分配 KV 时的清零操作，保留运行时清理路径（macOS/Android 用 madvise，Windows 用 VirtualAlloc，ime-191）。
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
# Windows 没有 madvise：KV 改用 VirtualAlloc 分配（新提交的页读出来是零，不写不进工作集），见 suzu_zero.h
string(REPLACE "buf = ggml_backend_alloc_ctx_tensors_from_buft(ctx.get(), buft); // real buffer"
  "buf = suzu_kv_alloc(ctx.get(), buft);
            if (!buf) buf = ggml_backend_alloc_ctx_tensors_from_buft(ctx.get(), buft); // real buffer" _kv "${_kv}")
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
if(WIN32)
  target_include_directories(llama PRIVATE "${SUZU_LLAMA_DIR}/ggml/src")   # ggml-backend-impl.h：替换缓冲的释放函数
endif()
