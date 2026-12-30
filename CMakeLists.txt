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

# KI-272：两种构建使用同一份核心清单，仅切换探针与拒绝探针的入口。
option(MF_WITH_PROBES "Include probe/test entry points (--test-*, --probe-*) in the binary" OFF)

set(MF_CORE_SOURCES
  src/app/Autostart.cpp
  src/app/CrashHandler.cpp
  src/app/SingleInstance.cpp
  src/app/TrayHost.cpp
  src/b5/DropCopyService.cpp
  src/b5/DropPolicy.cpp
  src/b5/ItemModel.cpp
  src/b5/ItemStorage.cpp
  src/b5/OleDrop.cpp
  src/b5/UndoStack.cpp
  src/capture/CaptureService.cpp
  src/common/CmdLine.cpp
  src/common/Dpi.cpp
  src/common/Hotkey.cpp
  src/common/Json.cpp
  src/common/Log.cpp
  src/common/Util.cpp
  src/config/ConfigStore.cpp
  src/main.cpp
  src/shell/IconService.cpp
  src/shell/LaunchService.cpp
  src/shell/ProcessWatcher.cpp
  src/shell/ShortcutService.cpp
  src/ui/Animator.cpp
  src/ui/BubbleWindow.cpp
  src/ui/CompositionHost.cpp
  src/ui/DesktopBackdrop.cpp
  src/ui/DesktopBackdropService.cpp
  src/ui/DesktopGrid.cpp
  src/ui/FolderWindow.cpp
  src/ui/FolderWindow/Animation.cpp
  src/ui/FolderWindow/Backdrop.cpp
  src/ui/FolderWindow/Diagnostics.cpp
  src/ui/FolderWindow/DpiAndPosition.cpp
  src/ui/FolderWindow/ExpansionAndKeys.cpp
  src/ui/FolderWindow/HoverAndFeedback.cpp
  src/ui/FolderWindow/LayoutAndHitTest.cpp
  src/ui/FolderWindow/Messages.cpp
  src/ui/FolderWindow/Presentation.cpp
  src/ui/FolderWindowB5.cpp
  src/ui/GlassShader.cpp
  src/ui/GpuGlass.cpp
  src/ui/LayoutEngine.cpp
  src/ui/Material.cpp
  src/ui/Renderer.cpp
  src/ui/Renderer/BubbleAndText.cpp
  src/ui/Renderer/CollapsedPreview.cpp
  src/ui/Renderer/ExpandedItems.cpp
  src/ui/Renderer/FrameDispatch.cpp
  src/ui/Renderer/Geometry.cpp
  src/ui/Renderer/MetricsAndAudit.cpp
  src/ui/Renderer/PanelContainer.cpp
  src/ui/Renderer/ResourceCache.cpp
  src/ui/SettingsWindow.cpp
  src/ui/Theme.cpp
)

set(MF_SOURCES ${MF_CORE_SOURCES})
if(MF_WITH_PROBES)
  set(MF_PROBE_SOURCES
    src/probe/CoexistScan.cpp
    src/probe/DxgiCapture.cpp
    src/probe/ProbeB5.cpp
    src/probe/ProbeB5/Completion.cpp
    src/probe/ProbeB5/DropCopy.cpp
    src/probe/ProbeB5/Fixture.cpp
    src/probe/ProbeB5/ItemActions.cpp
    src/probe/ProbeB5/Undo.cpp
    src/probe/ProbeB6.cpp
    src/probe/ProbeCapture.cpp
    src/probe/ProbeCrash.cpp
    src/probe/ProbeDcompShow.cpp
    src/probe/ProbeDesktopLayer.cpp
    src/probe/ProbeDesktopSnapshot.cpp
    src/probe/ProbeDispatch.cpp
    src/probe/ProbeDump.cpp
    src/probe/ProbeDuplication.cpp
    src/probe/ProbeDwmBackdrop.cpp
    src/probe/ProbeGlassChain.cpp
    src/probe/ProbeGlassSnapshot.cpp
    src/probe/ProbeGpuGlass.cpp
    src/probe/ProbeLayout.cpp
    src/probe/ProbeMaterial.cpp
    src/probe/ProbeRender.cpp
    src/probe/ProbeRender/Backdrop.cpp
    src/probe/ProbeRender/Overlays.cpp
    src/probe/ProbeRender/PagingAndHover.cpp
    src/probe/ProbeRender/Pixels.cpp
    src/probe/ProbeRender/StateMatrix.cpp
    src/probe/ProbeRender/Theme.cpp
    src/probe/ProbeSettings.cpp
    src/probe/ProbeShellServices.cpp
    src/probe/ProbeShots.cpp
    src/probe/ProbeWidget.cpp
    src/probe/ProbeWidget/Animation.cpp
    src/probe/ProbeWidget/DirectionAndRelayout.cpp
    src/probe/ProbeWidget/DragAndSnap.cpp
    src/probe/ProbeWidget/GrowthAndViewport.cpp
    src/probe/ProbeWidget/InteractionAndFeedback.cpp
    src/probe/ProbeWidget/KeyboardAndPaging.cpp
    src/probe/ProbeWidget/LayoutAndHitTest.cpp
    src/probe/ProbeWidget/MorphContinuity.cpp
    src/probe/ProbeWidget/MorphEndpoints.cpp
    src/probe/ProbeWidget/TextAndCollapse.cpp
    src/probe/ProbeWidgetDrag.cpp
    src/probe/ProbeWidgetPacing.cpp
    src/probe/ShellDesktopLayer.cpp
    src/probe/ShotCapture.cpp
  )
  list(APPEND MF_SOURCES ${MF_PROBE_SOURCES})
else()
  list(APPEND MF_SOURCES tools/no-probes/NoProbeDispatch.cpp)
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
  shell32 comctl32 version advapi32 shlwapi ole32 uuid gdi32
  dbghelp
)

# 每批新增源文件后 Ninja 会自动重跑 glob（CONFIGURE_DEPENDS）
