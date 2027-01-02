cmake_minimum_required(VERSION 3.20)
project(suzu_render_core LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(suzu_render_core STATIC
  src/comment.cpp
  src/skin_geom.cpp
  src/image_ops.cpp
  src/text_style.cpp
  src/layout.cpp
  src/decor_ops.cpp
  src/c_api.cpp
  src/json_reader.cpp
  src/glb_loader.cpp
  src/glb_textures.cpp
  src/texture_map.cpp
  src/surface_maps.cpp
  src/scene_theme.cpp
  src/scene_motion.cpp
  src/scene_parts.cpp
  src/scene_deform.cpp
  src/scene_clearance.cpp
  src/scene_parts_load.cpp
  src/scene_states.cpp
  src/scene_place.cpp
  src/scene_sprite.cpp
  src/scene_particles.cpp
  src/scene_tremor.cpp
  src/scene_pager.cpp
  src/scene_texture.cpp
  src/scene_renderer.cpp
  src/scene_shade.cpp
  src/scene_mesh_raster.cpp
  src/mesh_tracer.cpp
  src/mesh_pool.cpp
  src/ray_shadow.cpp
  src/scene_refract.cpp
  src/scene_overlays.cpp
  src/scene_adjust.cpp
  src/scene_glow.cpp
  src/scene_environment.cpp
  src/scene_glass.cpp
  src/scene_bloom.cpp
  src/scene_linear.cpp
  src/pixel_theme.cpp
  src/pixel_place.cpp
  src/pixel_paint.cpp
  src/pixel_text.cpp
  src/stroke.cpp
  src/appearance/json_edit.cpp
  src/appearance/nodes.cpp
  src/appearance/schema.cpp
  src/appearance/scene_editor.cpp
  src/appearance/scene_editor_ext.cpp
  src/appearance/scene_editor_groups.cpp
  src/appearance/scene_editor_parts.cpp
  src/appearance/particle_presets.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(suzu_render_core PUBLIC Threads::Threads)
target_include_directories(suzu_render_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(MSVC)
  target_compile_options(suzu_render_core PRIVATE /utf-8 /W4)
else()
  target_compile_options(suzu_render_core PRIVATE -Wall -Wextra)
endif()

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  set(_suzu_render_default_tests ON)
else()
  set(_suzu_render_default_tests OFF)
endif()
option(SUZU_RENDER_BUILD_TESTS "Build suzu_render_core unit tests and headless renderer" ${_suzu_render_default_tests})
if(SUZU_RENDER_BUILD_TESTS)
  enable_testing()

  add_executable(suzu_render_tests
    tests/render_core_tests.cpp
    tests/scene_tests.cpp
    tests/scene_motion_tests.cpp
    tests/scene_parts_tests.cpp
    tests/scene_glow_tests.cpp
    tests/surroundings_tests.cpp
    tests/refraction_tests.cpp
    tests/ray_shadow_tests.cpp
    tests/group_tests.cpp
    tests/texture_tests.cpp
    tests/dynamic_range_tests.cpp
    tests/particle_tests.cpp
    tests/pixel_tests.cpp
    tests/stroke_tests.cpp
    tests/text_style_tests.cpp
    tests/appearance_tests.cpp
    tests/redraw_tests.cpp
  )
  target_link_libraries(suzu_render_tests PRIVATE suzu_render_core)
  target_compile_definitions(suzu_render_tests PRIVATE
    SUZU_RENDER_THEMES="${CMAKE_CURRENT_SOURCE_DIR}/themes"
    SUZU_RENDER_SCENES="${CMAKE_CURRENT_SOURCE_DIR}/tests/scenes"
  )
  if(MSVC)
    target_compile_options(suzu_render_tests PRIVATE /utf-8 /W4)
  else()
    target_compile_options(suzu_render_tests PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME suzu_render_tests COMMAND suzu_render_tests)

  add_executable(suzu_render_headless
    tools/headless_main.cpp
  )
  target_link_libraries(suzu_render_headless PRIVATE suzu_render_core)
  if(MSVC)
    target_compile_options(suzu_render_headless PRIVATE /utf-8 /W4)
  else()
    target_compile_options(suzu_render_headless PRIVATE -Wall -Wextra)
  endif()

  # 场景计时，只编译，不算测试。看数字时要用 Release
  add_executable(suzu_render_bench
    tools/scene_bench.cpp
  )
  target_link_libraries(suzu_render_bench PRIVATE suzu_render_core)
  target_compile_definitions(suzu_render_bench PRIVATE
    SUZU_RENDER_THEMES="${CMAKE_CURRENT_SOURCE_DIR}/themes"
    SUZU_RENDER_SCENES="${CMAKE_CURRENT_SOURCE_DIR}/tests/scenes"
  )
  if(MSVC)
    target_compile_options(suzu_render_bench PRIVATE /utf-8 /W4)
  else()
    target_compile_options(suzu_render_bench PRIVATE -Wall -Wextra)
  endif()

  # Headless 像素级视觉回归测试集（入库参考图在 tests/golden/*.png）
  set(_suzu_render_golden_presets
    classic_light_h
    classic_dark_v
    skin_full_decor
    pill_light_h
    emoji_baseline_h
    card_grid_gradient
    minimal_inline
  )
  foreach(_preset IN LISTS _suzu_render_golden_presets)
    add_test(
      NAME "suzu_render_golden_${_preset}"
      COMMAND suzu_render_headless
              --preset "${_preset}"
              --out "${CMAKE_CURRENT_BINARY_DIR}/golden_${_preset}_actual.png"
              --diff "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/${_preset}.png"
              --max-diff 2
    )
  endforeach()

  # 场景主题：引擎代码不含主题名，每份主题只是 themes/ 下的数据
  foreach(_theme IN ITEMS frosted_glass paper_light crystal celestial_orrery liquid_prism alchemy)
    add_test(
      NAME "suzu_render_golden_scene_${_theme}"
      COMMAND suzu_render_headless
              --preset pill_light_h
              --theme "${CMAKE_CURRENT_SOURCE_DIR}/themes/${_theme}.json"
              --out "${CMAKE_CURRENT_BINARY_DIR}/golden_scene_${_theme}_actual.png"
              --diff "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/scene_${_theme}.png"
              --max-diff 3
    )
  endforeach()
  # 只用于测试的场景，不放进 themes/：设置程序的自检按那个目录里的名单核对
  add_test(
    NAME suzu_render_golden_scene_brass_plate
    COMMAND suzu_render_headless
            --preset pill_light_h
            --theme "${CMAKE_CURRENT_SOURCE_DIR}/tests/scenes/brass_plate.json"
            --out "${CMAKE_CURRENT_BINARY_DIR}/golden_scene_brass_plate_actual.png"
            --diff "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/scene_brass_plate.png"
            --max-diff 3
  )
  add_test(
    NAME suzu_render_golden_scene_mac_scroll
    COMMAND suzu_render_headless
            --preset mac_scroll_h
            --theme "${CMAKE_CURRENT_SOURCE_DIR}/themes/celestial_orrery.json"
            --out "${CMAKE_CURRENT_BINARY_DIR}/golden_scene_mac_scroll_actual.png"
            --diff "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/scene_mac_scroll.png"
            --max-diff 3
  )
endif()
