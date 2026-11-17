cmake_minimum_required(VERSION 3.20)
project(UltraWall VERSION 0.4.3 LANGUAGES C)

if(NOT MSVC)
    message(FATAL_ERROR "UltraWall is built with MSVC (run scripts/build.ps1)")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(OUT_DIR ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR})

add_compile_options(/utf-8 /W3 /wd4244 /wd4267 /wd4305 /wd4996 /wd4100 /wd4201 /wd4204)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)
add_compile_definitions(UW_HAS_AI)
# symbols for crash diagnosis (does not change optimisation)
add_compile_options($<$<CONFIG:Release>:/Zi>)
add_link_options($<$<CONFIG:Release>:/DEBUG>  $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

# ---------------------------------------------------------------- FFmpeg (LGPL, shared)
set(FFMPEG_DIR ${CMAKE_SOURCE_DIR}/deps/ffmpeg)
if(NOT EXISTS ${FFMPEG_DIR}/include/libavcodec/avcodec.h)
    message(FATAL_ERROR "FFmpeg not found - run scripts/fetch_deps.ps1 first")
endif()
add_library(ffmpeg INTERFACE)
target_include_directories(ffmpeg SYSTEM INTERFACE ${FFMPEG_DIR}/include)
target_link_libraries(ffmpeg INTERFACE
    ${FFMPEG_DIR}/lib/avformat.lib ${FFMPEG_DIR}/lib/avcodec.lib ${FFMPEG_DIR}/lib/avutil.lib
    ${FFMPEG_DIR}/lib/swscale.lib ${FFMPEG_DIR}/lib/swresample.lib)

# ---------------------------------------------------------------- local AI components (speech / text recognition)
# The ONNX Runtime and sherpa-onnx DLLs are never linked: src/vision/components.c checks their SHA-256 and loads them at
# run time, so the program starts without them and the settings page can download / delete them. Only headers here.
# bzip2 (BSD-style licence) unpacks the official .tar.bz2 component packages without relying on system tools.
set(BZIP2_DIR ${CMAKE_SOURCE_DIR}/deps/bzip2/bzip2-1.0.8)
set(ORT_INCLUDE ${CMAKE_SOURCE_DIR}/deps/onnxruntime/include)
set(SHERPA_DIR ${CMAKE_SOURCE_DIR}/deps/sherpa-onnx/sherpa-onnx-v2.0.1-win-x64-shared-MT-Release-no-tts)
if(NOT EXISTS ${BZIP2_DIR}/bzlib.c OR NOT EXISTS ${ORT_INCLUDE}/onnxruntime_c_api.h OR NOT EXISTS ${SHERPA_DIR}/include/sherpa-onnx/c-api/c-api.h)
    message(FATAL_ERROR "bzip2 / ONNX Runtime / sherpa-onnx not found - run scripts/fetch_deps.ps1 first")
endif()
set(BZIP2_SOURCES ${BZIP2_DIR}/blocksort.c ${BZIP2_DIR}/huffman.c ${BZIP2_DIR}/crctable.c ${BZIP2_DIR}/randtable.c
    ${BZIP2_DIR}/compress.c ${BZIP2_DIR}/decompress.c ${BZIP2_DIR}/bzlib.c)
# the background removal model (U2-Net "u2netp", Apache-2.0, 4.7 MB) ships with the program; scripts/fetch_deps.ps1 gets it
set(MATTING_MODEL ${CMAKE_SOURCE_DIR}/deps/matting_u2netp/u2netp.onnx)
set(AI_RUNTIME_DLLS ${SHERPA_DIR}/lib/onnxruntime.dll ${SHERPA_DIR}/lib/onnxruntime_providers_shared.dll ${SHERPA_DIR}/lib/sherpa-onnx-c-api.dll)

# ---------------------------------------------------------------- FreeType (static, no optional deps)
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/freetype EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- shaders (fxc -> headers)
find_program(FXC fxc REQUIRED)
set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})
file(GLOB SHADER_INCLUDES ${CMAKE_SOURCE_DIR}/shaders/*.hlsli)
set(SHADER_HEADERS)
function(uw_shader name profile)
    set(src ${CMAKE_SOURCE_DIR}/shaders/${name}.hlsl)
    set(out ${SHADER_OUT}/${name}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${FXC} /nologo /O3 /T ${profile} /E main /Vn g_${name} /Fh ${out} ${src}
        DEPENDS ${src} ${SHADER_INCLUDES}
        COMMENT "fxc ${name}.hlsl")
    set(SHADER_HEADERS ${SHADER_HEADERS} ${out} PARENT_SCOPE)
endfunction()
file(GLOB VS_FILES RELATIVE ${CMAKE_SOURCE_DIR}/shaders ${CMAKE_SOURCE_DIR}/shaders/*_vs.hlsl)
file(GLOB PS_FILES RELATIVE ${CMAKE_SOURCE_DIR}/shaders ${CMAKE_SOURCE_DIR}/shaders/*_ps.hlsl)
foreach(f ${VS_FILES})
    string(REPLACE ".hlsl" "" n ${f})
    uw_shader(${n} vs_5_0)
endforeach()
foreach(f ${PS_FILES})
    string(REPLACE ".hlsl" "" n ${f})
    uw_shader(${n} ps_5_0)
endforeach()
add_custom_target(uw_shaders DEPENDS ${SHADER_HEADERS})

# ---------------------------------------------------------------- core library
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.c)
list(REMOVE_ITEM CORE_SOURCES ${CMAKE_SOURCE_DIR}/src/main.c)
# Lua 5.4 for the interactive scripts of a .uwv. Only the core + the base / coroutine / table / string / math / utf8
# libraries are vendored (no io, os, package, debug): see third_party/lua/README.md
file(GLOB LUA_SOURCES ${CMAKE_SOURCE_DIR}/third_party/lua/*.c)
# the runtime prelude (src/interact/prelude.lua) is compiled into the program as a byte array
set(LUA_PRELUDE ${CMAKE_SOURCE_DIR}/src/interact/prelude.lua)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LUA_PRELUDE})
file(READ ${LUA_PRELUDE} LUA_PRELUDE_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," LUA_PRELUDE_HEX "${LUA_PRELUDE_HEX}")
file(WRITE ${SHADER_OUT}/lua_prelude.h "/* generated from src/interact/prelude.lua */\nstatic const unsigned char k_lua_prelude[] = { ${LUA_PRELUDE_HEX} 0 };\n")
# the effect shader's source is also compiled in as text: custom effects (src/compose/fxcode.c) are built from it at run time
set(FX_SOURCE ${CMAKE_SOURCE_DIR}/shaders/fx_ps.hlsl)
set(FX_COMMON ${CMAKE_SOURCE_DIR}/shaders/common.hlsli)
set(XFADE_SOURCE ${CMAKE_SOURCE_DIR}/shaders/xfade_ps.hlsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${FX_SOURCE} ${FX_COMMON} ${XFADE_SOURCE})
file(READ ${XFADE_SOURCE} XFADE_SOURCE_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," XFADE_SOURCE_HEX "${XFADE_SOURCE_HEX}")
file(READ ${FX_SOURCE} FX_SOURCE_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," FX_SOURCE_HEX "${FX_SOURCE_HEX}")
file(READ ${FX_COMMON} FX_COMMON_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," FX_COMMON_HEX "${FX_COMMON_HEX}")
file(WRITE ${SHADER_OUT}/fx_source.h "/* generated from shaders/fx_ps.hlsl and shaders/common.hlsli */\nstatic const unsigned char k_fx_source[] = { ${FX_SOURCE_HEX} 0 };\nstatic const unsigned char k_fx_common[] = { ${FX_COMMON_HEX} 0 };\nstatic const unsigned char k_xfade_source[] = { ${XFADE_SOURCE_HEX} 0 };\n")
# every shader file as text too: get_source target=shader shows the assistant how the program draws (read only)
file(GLOB UW_ALL_SHADER_FILES ${CMAKE_SOURCE_DIR}/shaders/*.hlsl ${CMAKE_SOURCE_DIR}/shaders/*.hlsli)
list(SORT UW_ALL_SHADER_FILES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${UW_ALL_SHADER_FILES})
set(UW_SHADER_DATA "")
set(UW_SHADER_TABLE "")
set(UW_SHADER_I 0)
foreach(f ${UW_ALL_SHADER_FILES})
    get_filename_component(n ${f} NAME)
    file(READ ${f} hx HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hx "${hx}")
    string(APPEND UW_SHADER_DATA "static const unsigned char k_shader_src_${UW_SHADER_I}[] = { ${hx} 0 };\n")
    string(APPEND UW_SHADER_TABLE "    { \"${n}\", k_shader_src_${UW_SHADER_I} },\n")
    math(EXPR UW_SHADER_I "${UW_SHADER_I} + 1")
endforeach()
file(WRITE ${SHADER_OUT}/shader_sources.h "/* generated from shaders/*.hlsl(i) */\n${UW_SHADER_DATA}static const struct { const char *name; const unsigned char *src; } k_shader_sources[] = {\n${UW_SHADER_TABLE}};\n")
add_library(uwcore STATIC ${CORE_SOURCES}
    third_party/yyjson/yyjson.c
    third_party/qrcodegen/qrcodegen.c
    ${LUA_SOURCES}
    ${BZIP2_SOURCES})
add_dependencies(uwcore uw_shaders)
target_include_directories(uwcore PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${SHADER_OUT}
    ${CMAKE_SOURCE_DIR}/third_party/clay
    ${CMAKE_SOURCE_DIR}/third_party/yyjson
    ${CMAKE_SOURCE_DIR}/third_party/stb
    ${CMAKE_SOURCE_DIR}/third_party/miniaudio
    ${CMAKE_SOURCE_DIR}/third_party/qrcodegen
    ${CMAKE_SOURCE_DIR}/third_party/lua
    ${BZIP2_DIR})
target_include_directories(uwcore SYSTEM PRIVATE ${ORT_INCLUDE} ${SHERPA_DIR}/include)
target_link_libraries(uwcore PUBLIC ffmpeg freetype
    d3d11 d3dcompiler dxgi dxguid winmm dwmapi shcore imm32 shlwapi ole32 oleaut32 uuid comdlg32 user32 gdi32 shell32
    advapi32 winhttp ws2_32 crypt32 version iphlpapi bcrypt)
set_source_files_properties(third_party/yyjson/yyjson.c third_party/qrcodegen/qrcodegen.c ${LUA_SOURCES} ${BZIP2_SOURCES}
    PROPERTIES COMPILE_OPTIONS "/W0")

# ---------------------------------------------------------------- executables
set(APP_RC ${CMAKE_SOURCE_DIR}/res/app.rc)
add_executable(UltraWall WIN32 src/main.c ${APP_RC})
target_link_libraries(UltraWall PRIVATE uwcore)
target_link_options(UltraWall PRIVATE /ENTRY:wmainCRTStartup /MANIFEST:NO)

add_executable(UltraWallCli src/main.c ${APP_RC})
target_link_libraries(UltraWallCli PRIVATE uwcore)
target_compile_definitions(UltraWallCli PRIVATE UW_CONSOLE=1)
target_link_options(UltraWallCli PRIVATE /MANIFEST:NO)

# runtime files next to the exe: FFmpeg DLLs, fonts, certificates
file(GLOB FFMPEG_DLLS ${FFMPEG_DIR}/bin/*.dll)
add_custom_command(TARGET UltraWall POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} ${OUT_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AI_RUNTIME_DLLS} ${OUT_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MATTING_MODEL} ${OUT_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets ${OUT_DIR}/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/docs ${OUT_DIR}/docs
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DIR}/bin/ffprobe.exe ${OUT_DIR}/tools/ffprobe.exe
    COMMENT "Copying runtime files")

# ---------------------------------------------------------------- tests
enable_testing()
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/*.c)
if(TEST_SOURCES)
    add_executable(uwtests ${TEST_SOURCES})
    target_link_libraries(uwtests PRIVATE uwcore)
    add_test(NAME unit COMMAND uwtests WORKING_DIRECTORY ${OUT_DIR})
endif()
