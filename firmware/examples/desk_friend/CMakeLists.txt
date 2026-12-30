cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS ../common ../../components)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(desk_friend)

# This chip's ROM holds an older JPEG decoder with the same names, and the linker prefers
# it. LVGL needs its own.
idf_component_get_property(lvgl lvgl__lvgl COMPONENT_LIB)
target_compile_definitions(${lvgl} PRIVATE jd_prepare=lv_jd_prepare jd_decomp=lv_jd_decomp)
