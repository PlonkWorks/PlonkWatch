# face_preview: draws watch faces on the PC, into PNG files.
#
#   cmake -S tools/face_preview -B build/face_preview && cmake --build build/face_preview -j
#   build/face_preview/face_preview faces/workshop.json out.png
#
# (tools/render_faces.sh does both, for every face.)
#
# It compiles the SAME face engine as the watch (components/face_engine) with
# the SAME LVGL, so a preview shows the pixels the watch will draw. LVGL and
# cJSON come from managed_components/, which ESP-IDF downloads: run
# `idf.py reconfigure` once if that folder is missing.
cmake_minimum_required(VERSION 3.16)
project(face_preview C)

set(REPO ${CMAKE_CURRENT_LIST_DIR}/../..)
set(LVGL ${REPO}/managed_components/lvgl__lvgl)
set(CJSON ${REPO}/managed_components/espressif__cjson/cJSON)
set(ENGINE ${REPO}/components/face_engine)

if(NOT EXISTS ${LVGL}/lvgl.h OR NOT EXISTS ${CJSON}/cJSON.c)
    message(FATAL_ERROR "managed_components/ is missing LVGL or cJSON: run `idf.py reconfigure` in ${REPO} first")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

file(GLOB_RECURSE LVGL_SOURCES ${LVGL}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC ${LVGL} ${CMAKE_CURRENT_LIST_DIR})
# LVGL's settings for the preview are in lv_conf.h, next to this file.
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -w)   # LVGL's own warnings are not ours to fix

find_package(ZLIB REQUIRED)

add_executable(face_preview
    main.c
    ${ENGINE}/face_file.c
    ${ENGINE}/face_text.c
    ${ENGINE}/face_fonts.c
    ${ENGINE}/face_render.c
    # The theme and the launcher are plain LVGL too, so `--ui` draws the real ones.
    ${REPO}/components/watch_core/theme.c
    ${REPO}/components/watch_core/launcher.c
    ${CJSON}/cJSON.c
)
target_include_directories(face_preview PRIVATE ${ENGINE}/include ${ENGINE} ${CJSON}
    ${REPO}/components/watch_core/include ${REPO}/components/watch_core)
target_compile_options(face_preview PRIVATE -Wall -Wextra)
# Where assets/fonts/ is, so the tool runs from any folder.
target_compile_definitions(face_preview PRIVATE REPO_DIR="${REPO}")
target_link_libraries(face_preview PRIVATE lvgl ZLIB::ZLIB m)
