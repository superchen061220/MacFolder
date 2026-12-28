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

# ---- KI-272（2026-10-30）：探针是否编进产品 -------------------------------------
#   ON  = 开发、测试和实验预设显式开启。
#   OFF = 默认瘦身构建：递归排除 src/probe/ 下的所有 .cpp，改链
#         tools/no-probes/NoProbeDispatch.cpp（识别到 --test-*/--probe-* 就明确拒绝，不静默起主程序）。
#   ⚠ 两种构建共享同一份核心代码（同一个 glob 结果），不存在"门禁跑 A、用户拿 B"。
option(MF_WITH_PROBES "Include probe/test entry points (--test-*, --probe-*) in the binary" OFF)

# ⚠ 必须在 add_executable **之前**改 MF_SOURCES：CMake 的 target_sources 只能追加，
#   从已创建的 target 里移除源文件是不支持的（第一版写成 target_sources 追加 ⇒ OFF 无效）。
if(NOT MF_WITH_PROBES)
  file(GLOB_RECURSE MF_PROBE_CPP CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/probe/*.cpp)
  list(REMOVE_ITEM MF_SOURCES ${MF_PROBE_CPP})
  # ⚠ 产品版的分发实现**放在 tools/no-probes/ 而不是 src/**：src 下的 .cpp 会被上面的
  #   GLOB_RECURSE 一起收走 —— 留在 src 里要么和 probe 版定义撞车（LNK2005），
  #   要么被 #if 剔成空 TU，而依赖自检把 "#deps 0" 判成 stale binary（两次实测 exit 9）。
  list(APPEND MF_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/tools/no-probes/NoProbeDispatch.cpp)
  message(STATUS "MF_WITH_PROBES=OFF：瘦身构建，剔除 ${CMAKE_CURRENT_SOURCE_DIR}/src/probe/*.cpp")
endif()

add_executable(MacFolder WIN32 ${MF_SOURCES})

# ---- KI-285（2026-11-01）：应用清单与版本信息 -------------------------------------
#   为什么必须编进 exe（而不是运行时调 API）：
#     · DPI 感知（PerMonitorV2）要在**进程启动时**生效，代码调用晚一步；
#     · longPathAware / supportedOS 只能由清单声明；
#     · VERSIONINFO 让"属性 → 详细信息"能读出产品名与版本（交付可核对）。
#   `.rc` 走 MSVC 的 rc.exe，所以只在 MSVC 下加（非 MSVC 工具链不认识 .rc）。
if(MSVC)
  target_sources(MacFolder PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/assets/MacFolder.rc)
  # rc.exe 不一定向 Ninja 报告资源依赖，显式跟踪两个项目输入。
  set_source_files_properties(assets/MacFolder.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/assets/MacFolder.manifest")
  # manifest 由 .rc 里的 RT_MANIFEST 嵌入；关掉链接器自动生成的默认清单，避免两份打架
  target_link_options(MacFolder PRIVATE /MANIFEST:NO)
endif()

if(MF_WITH_PROBES)
  target_compile_definitions(MacFolder PRIVATE MF_WITH_PROBES=1)
  message(STATUS "MF_WITH_PROBES=ON：包含探针入口")
  add_custom_target(check
    COMMAND $<TARGET_FILE:MacFolder> "--test-config=${CMAKE_CURRENT_BINARY_DIR}/check-config"
    COMMAND $<TARGET_FILE:MacFolder> "--test-layout=${CMAKE_CURRENT_BINARY_DIR}/check-layout"
    DEPENDS MacFolder VERBATIM)
endif()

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
  shell32 comctl32 version advapi32 shlwapi ole32
  dbghelp
)

# 每批新增源文件后 Ninja 会自动重跑 glob（CONFIGURE_DEPENDS）
