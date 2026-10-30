cmake_minimum_required(VERSION 3.20)

# MacFolder —— Windows 桌面「程序文件夹」（macOS 风格）
# B1 范围：工程骨架 + common 模块 + app/ui 雏形 + 四支探针（--probe-*）
# 口径：C++20 / /W4 / /permissive- / UNICODE / 零第三方依赖（设计-v4 §8）

project(MacFolder LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "MacFolder 只支持 Windows（Win32 + Direct2D + DirectComposition）")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 统一把 Release/Debug 的输出放到 bin/，避免 Debug/Release 子目录差异（.gitignore 已忽略 /bin/）
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# UNICODE 必须定义，否则 TCHAR/CreateWindow 等宽字符 API 全部退化成 ANSI 版
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

if(MSVC)
  # /W4 是 B1 验收项；/permissive- 打开标准一致性；/Zc 系列减少 MSVC 专属行为
  add_compile_options(/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /EHsc /utf-8)
  # 警告当错误会挡住「零新增警告」的判定粒度 —— 保持警告为警告，由自检脚本统计
endif()

file(GLOB_RECURSE MF_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
)

add_executable(MacFolder WIN32 ${MF_SOURCES})

# src/ 是 include 根（源码里写 #include "common/Log.h"）
target_include_directories(MacFolder PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# 链接：D2D/DWrite/WIC（渲染与图标）、DXGI/D3D11（抓帧）、DComp（材质链路线 2）、
#       DwmApi（帧对齐）、Shell32/Comctl32（托盘与外壳服务）、Shcore（DPI）、
#       DbgHelp（崩溃 minidump，2026-10-30 / KI-263）
# ⚠ B4 切片 2：**补 dwrite** —— Renderer 用 DirectWrite 排名称（B4 计划已把它列为前置；
#   缺它会直接链接失败）。
target_link_libraries(MacFolder PRIVATE
  d2d1 dwrite
  d3d11 dxgi dxguid dcomp dwmapi
  windowscodecs
  shell32 comctl32 advapi32 shlwapi ole32
  dbghelp
)

# 每批新增源文件后 Ninja 会自动重跑 glob（CONFIGURE_DEPENDS）
