# 候选排序解释工具：离线开发工具，不进产品构建。
#   cmake -S tools/rank_explain -B tmp/rank-explain-on  -DCMAKE_BUILD_TYPE=Release              # 开观察点
#   cmake -S tools/rank_explain -B tmp/rank-explain-off -DCMAKE_BUILD_TYPE=Release -DSUZU_RANK_EXPLAIN=OFF
# 只有这里给业务层加 SUZU_RANK_EXPLAIN=1；core/logic/tests 与各端产品构建都不定义，观察点编译不进去。
cmake_minimum_required(VERSION 3.20)
project(suzu_rank_explain CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(SUZU_RANK_EXPLAIN "编译排序解释观察点" ON)
add_subdirectory(../../core/logic suzu_logic)
add_executable(suzu_rank_explain explain_main.cpp ../../core/pipeline/rerank_ledger.cpp)
target_link_libraries(suzu_rank_explain PRIVATE suzu_logic)
target_include_directories(suzu_rank_explain PRIVATE ../../core)
if(SUZU_RANK_EXPLAIN)
  target_compile_definitions(suzu_logic PUBLIC SUZU_RANK_EXPLAIN=1)
else()
  target_compile_definitions(suzu_logic PUBLIC SUZU_RANK_EXPLAIN=0)
endif()
if(MSVC)
  target_compile_options(suzu_rank_explain PRIVATE /utf-8)
else()
  target_compile_options(suzu_rank_explain PRIVATE -Wall -Wextra)
  target_compile_options(suzu_logic PRIVATE -Wall -Wextra)
endif()
