# Suzu 业务层（移植自原 rime/lua 下的 Suzu 自有模块）：不依赖 librime，也不依赖推理核心的实现，可独立单测。
cmake_minimum_required(VERSION 3.20)
if(NOT TARGET suzu_logic)
  add_library(suzu_logic STATIC
    utf8.cpp
    clock.cpp
    json.cpp
    files.cpp
    rank_unified.cpp
    glyph_guard.cpp
    personal_pairs.cpp
    yield_memory.cpp
    yield_top.cpp
    latin_word.cpp
    recent_words.cpp
    select_info.cpp
    context_text.cpp
    context_carry.cpp
    input_log.cpp
    ai_backend.cpp
    shared.cpp
    runtime_overrides.cpp
    filter_config.cpp
    mixed_preedit.cpp
    rerank_filter.cpp
    rerank_text.cpp
    rerank_processor.cpp
    ab_question.cpp
    formula_variants.cpp
    shuangpin.cpp
    spelling_rules.cpp
    t9.cpp)
  target_include_directories(suzu_logic PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
  target_compile_features(suzu_logic PUBLIC cxx_std_17)
  set_target_properties(suzu_logic PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(MSVC)
    target_compile_options(suzu_logic PRIVATE /utf-8)
  endif()
endif()
