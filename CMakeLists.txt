cmake_minimum_required(VERSION 3.20)
project(UltraWall VERSION 0.2.0 LANGUAGES C)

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
add_library(uwcore STATIC ${CORE_SOURCES}
    third_party/yyjson/yyjson.c
    third_party/qrcodegen/qrcodegen.c)
add_dependencies(uwcore uw_shaders)
target_include_directories(uwcore PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${SHADER_OUT}
    ${CMAKE_SOURCE_DIR}/third_party/clay
    ${CMAKE_SOURCE_DIR}/third_party/yyjson
    ${CMAKE_SOURCE_DIR}/third_party/stb
    ${CMAKE_SOURCE_DIR}/third_party/miniaudio
    ${CMAKE_SOURCE_DIR}/third_party/qrcodegen)
target_link_libraries(uwcore PUBLIC ffmpeg freetype
    d3d11 dxgi dxguid winmm dwmapi shcore imm32 shlwapi ole32 oleaut32 uuid comdlg32 user32 gdi32 shell32
    advapi32 winhttp ws2_32 crypt32 version iphlpapi)
set_source_files_properties(third_party/yyjson/yyjson.c third_party/qrcodegen/qrcodegen.c PROPERTIES COMPILE_OPTIONS "/W0")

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
