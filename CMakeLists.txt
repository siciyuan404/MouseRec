cmake_minimum_required(VERSION 3.20)
project(MouseRec CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 版本号(用于崩溃 dump 命名/日志/符号归档目录)
# 优先用 git describe, 失败则用默认值
execute_process(
    COMMAND git describe --tags --always --dirty
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_DESC
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT GIT_DESC)
    set(GIT_DESC "0.1.0")
endif()
set(MOUSEREC_VERSION "${GIT_DESC}" CACHE STRING "MouseRec version")
message(STATUS "MouseRec version: ${MOUSEREC_VERSION}")

# AddressSanitizer 选项(Step 9)
# 注意: ASan 要求动态 CRT(/MD), 与默认的静态 /MT 互斥; 开启 ASan 时自动切到 /MD。
option(MOUSEREC_USE_ASAN "Enable AddressSanitizer (Debug only, requires dynamic CRT)" OFF)

if(MOUSEREC_USE_ASAN)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
else()
    # 静态链接 CRT, 保证单 exe 无运行时依赖
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT WIN32)
    message(FATAL_ERROR "MouseRec 仅支持 Windows")
endif()

# Release 也生成 PDB(Step 1): /Zi 编译 + /DEBUG 链接, 用于符号归档与崩溃反查
# (具体配置在 add_executable 之后, 见下方 target_compile_options/target_link_options)

# P1 用 CONSOLE 子系统, 方便看 printf 调试输出; P6 UI 打磨时再改 WIN32
add_executable(MouseRec WIN32
    src/main.cpp
    src/desktop_dup.cpp
    src/recorder.cpp
    src/cursor.cpp
    src/scaler.cpp
    src/audio_capture.cpp
    src/recording_worker.cpp
    src/app.cpp
    src/ui/d2d_factory.cpp
    src/ui/base_window.cpp
    src/ui/main_window.cpp
    src/ui/crop_overlay.cpp
    src/crash/crash_handler.cpp
    src/crash/ring_log.cpp
    src/crash/crash_uploader.cpp
    src/util/http_client.cpp
    src/update/semver.cpp
)

target_include_directories(MouseRec PRIVATE src)

# DXGI/D3D11/MF 均为系统组件
target_link_libraries(MouseRec PRIVATE
    d3d11
    dxgi
    d3dcompiler
    mfplat
    mfreadwrite
    mfuuid
    strmiids
    ole32
    oleaut32
    mmdevapi
    user32
    gdi32
    d2d1
    dwrite
    shcore
    comdlg32
    shell32
    dbghelp
    winhttp
)

# Unicode 入口
target_compile_definitions(MouseRec PRIVATE UNICODE _UNICODE
                          MOUSEREC_VERSION="${MOUSEREC_VERSION}"
                          MOUSEREC_UPDATE_URL=L"https://raw.githubusercontent.com/siciyuan404/MouseRec/main/releases/latest.json"
                          MOUSEREC_RELEASES_URL=L"https://github.com/siciyuan404/MouseRec/releases")
# 源文件含中文注释, 必须按 UTF-8 解析（否则 MSVC 按 GBK 误解析导致语法错误）
# /EHa: 让 try/catch(...) 能捕获 SEH 异常(访问违规等), 避免录制中静默崩溃
target_compile_options(MouseRec PRIVATE /W4 /utf-8 /Zc:preprocessor /EHa)

# Release 生成 PDB(符号归档与崩溃反查必需)
if(MSVC)
    target_compile_options(MouseRec PRIVATE
        $<$<CONFIG:Release>:/Zi>
        $<$<CONFIG:RelWithDebInfo>:/Zi>)
    target_link_options(MouseRec PRIVATE
        $<$<CONFIG:Release>:/DEBUG>
        $<$<CONFIG:RelWithDebInfo>:/DEBUG>)
endif()

# AddressSanitizer (Step 9)
# 用法: cmake -B build -DMOUSEREC_USE_ASAN=ON && cmake --build build --config Debug
if(MOUSEREC_USE_ASAN)
    target_compile_options(MouseRec PRIVATE /fsanitize=address)
    # 复制 MSVC ASan 运行时 DLL 到 exe 目录(否则运行时找不到 asan)
    # msvc_asan_dll.x64.exe 实际是 DLL(尽管扩展名是 .exe), 与 cl.exe 同目录
    add_custom_command(TARGET MouseRec POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CXX_COMPILER_DIR}/msvc_asan_dll.x64.exe"
            "$<TARGET_FILE_DIR:MouseRec>/msvc_asan_dll.x64.exe"
        COMMENT "复制 ASan 运行时 DLL"
    )
    message(STATUS "AddressSanitizer 已启用(动态 CRT); 运行需 msvc_asan_dll.x64.exe")
endif()

# Step 1: 符号归档目标 — 把 exe + pdb 拷到 symbols/<version>/
add_custom_target(archive_symbols
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/symbols/${MOUSEREC_VERSION}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:MouseRec>" "${CMAKE_SOURCE_DIR}/symbols/${MOUSEREC_VERSION}/"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE_DIR:MouseRec>/MouseRec.pdb" "${CMAKE_SOURCE_DIR}/symbols/${MOUSEREC_VERSION}/"
    COMMAND ${CMAKE_COMMAND} -E echo "符号已归档到 symbols/${MOUSEREC_VERSION}/"
    DEPENDS MouseRec
    COMMENT "归档 exe + pdb 到 symbols/${MOUSEREC_VERSION}/"
)
