# 把 Vulkan 后端加进目标：着色器在编译时转成 SPIR-V，嵌进源码。需要 Vulkan SDK（头文件与 glslc）
function(suzu_add_vulkan target)
  find_program(SUZU_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  find_path(SUZU_VULKAN_INCLUDE vulkan/vulkan.h HINTS "$ENV{VULKAN_SDK}/Include" "$ENV{VULKAN_SDK}/include" REQUIRED)
  set(dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  set(gen "${CMAKE_CURRENT_BINARY_DIR}/vulkan-shaders")
  file(MAKE_DIRECTORY "${gen}")
  foreach(s matmul attend norm refiner_norm refiner_conv refiner_attend refiner_gate refiner_memory)
    add_custom_command(OUTPUT "${gen}/${s}.spv.inc"
      COMMAND "${SUZU_GLSLC}" --target-env=vulkan1.3 -O -mfmt=c "${dir}/${s}.comp" -o "${gen}/${s}.spv.inc"
      DEPENDS "${dir}/${s}.comp" "${dir}/common.glsl" "${dir}/refiner.glsl" VERBATIM)
    list(APPEND out "${gen}/${s}.spv.inc")
  endforeach()
  target_sources(${target} PRIVATE "${dir}/vulkan.cpp" "${dir}/../../model/refiner_vulkan.cpp" ${out})
  target_include_directories(${target} PRIVATE "${gen}" "${SUZU_VULKAN_INCLUDE}")
  target_compile_definitions(${target} PRIVATE SUZU_VULKAN)
endfunction()
