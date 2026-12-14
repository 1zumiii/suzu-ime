# b11632 的 ggml_backend_sched_new 默认按 graph_size 预留跨后端 split 缓冲区（每个 context ~23.7 MB）。
# 单后端（如纯 CPU）不会发生跨后端拆分，将最大 split 数收紧为 2（双模+纠错 4 个 context 共省 ~94 MB）。
set(_sched_src "${SUZU_LLAMA_DIR}/ggml/src/ggml-backend.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_sched_src}")
file(READ "${_sched_src}" _sched)
string(REPLACE "\r\n" "\n" _sched "${_sched}")
string(SHA256 _sched_hash "${_sched}")
if(NOT _sched_hash STREQUAL "43dea13b13c2a15afd83f53515f3488c17072fc107a6ba4a5e0370f90b4fe7ff")
  message(WARNING "ggml-backend.cpp 与 b11632 不符，跳过单后端调度缓冲收缩")
  return()
endif()
string(REPLACE
  "const size_t ggml_sched_max_splits = graph_size; // at most there is one split for each node in the graph"
  "const size_t ggml_sched_max_splits = n_backends == 1 ? 2 : graph_size; // single backend never splits across devices"
  _sched "${_sched}")
set(_generated_sched "${CMAKE_CURRENT_BINARY_DIR}/suzu_ggml_backend.cpp")
file(CONFIGURE OUTPUT "${_generated_sched}" CONTENT "@_sched@" @ONLY)
get_target_property(_base_sources ggml-base SOURCES)
list(FILTER _base_sources EXCLUDE REGEX "(^|/)ggml-backend\\.cpp$")
set_property(TARGET ggml-base PROPERTY SOURCES "${_base_sources};${_generated_sched}")
unset(_sched)
