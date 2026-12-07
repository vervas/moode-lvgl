# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.16)
project(moode_lvgl C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Display backend: SDL2 (desktop dev) or FB (Pi: /dev/fb0 + evdev touch)
set(MOODE_BACKEND "SDL2" CACHE STRING "Display backend: SDL2 or FB")
option(MOODE_PROFILE "LVGL perf/mem monitor overlays" OFF)
message(STATUS "moode-lvgl backend: ${MOODE_BACKEND}")

# -------------------------------------------------------------------------
# LVGL (lib/lvgl, v9.2.2) and cJSON (lib/cJSON, v1.7.18)
# -------------------------------------------------------------------------
set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/conf/lv_conf.h" CACHE STRING "")
set(LV_CONF_INCLUDE_SIMPLE OFF CACHE BOOL "")
set(LV_LVGL_H_INCLUDE_SIMPLE ON CACHE BOOL "")
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "")
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "")
add_subdirectory(lib/lvgl)

add_library(cjson STATIC lib/cJSON/cJSON.c)
target_include_directories(cjson PUBLIC lib/cJSON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED libcurl)

set(BACKEND_DEFS "")
set(BACKEND_LIBS "")
if(MOODE_BACKEND STREQUAL "SDL2")
    pkg_check_modules(SDL2 REQUIRED sdl2)
    list(APPEND BACKEND_DEFS MOODE_USE_SDL)
    target_compile_definitions(lvgl PUBLIC MOODE_USE_SDL)
    target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/conf)
    target_link_directories(lvgl PUBLIC ${SDL2_LIBRARY_DIRS})
    target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})
elseif(MOODE_BACKEND STREQUAL "FB")
    list(APPEND BACKEND_DEFS MOODE_USE_FB)
    target_compile_definitions(lvgl PUBLIC MOODE_USE_FB)
else()
    message(FATAL_ERROR "Unknown MOODE_BACKEND: ${MOODE_BACKEND} (SDL2 or FB)")
endif()
if(MOODE_PROFILE)
    target_compile_definitions(lvgl PUBLIC MOODE_PROFILE)
endif()

# -------------------------------------------------------------------------
# moode-lvgl
# -------------------------------------------------------------------------
add_executable(moode-lvgl
    src/main.c
    src/http.c
    src/moode.c
    src/logos.c
    src/imgconv.c
    src/theme.c
    src/ui.c
    src/screen.c
    src/script.c
    src/font_body_16.c
    src/font_body_18.c
    src/font_body_22.c
    src/font_body_28.c
    src/font_title_22.c
    src/font_title_34.c
    src/font_icon_40.c
)
target_compile_definitions(moode-lvgl PRIVATE ${BACKEND_DEFS})
target_include_directories(moode-lvgl PRIVATE src lib/stb ${CURL_INCLUDE_DIRS})
target_link_directories(moode-lvgl PRIVATE ${CURL_LIBRARY_DIRS})
target_compile_options(moode-lvgl PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(moode-lvgl lvgl cjson ${CURL_LIBRARIES} m pthread)
# stb_image declares functions it never defines with STB_IMAGE_STATIC
set_source_files_properties(src/imgconv.c PROPERTIES COMPILE_OPTIONS -Wno-unused-function)
