cmake_minimum_required(VERSION 3.20)
project(MfRecheck LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "Windows only")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
add_compile_options(/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /EHsc /utf-8)

set(REPO "C:/Users/19155/Desktop/MacFolder" CACHE PATH "MacFolder 仓库根")

# test-hdr：直接 #include 仓库里的 DxgiCapture.cpp，测的是真实编译产物里的 ReadPixel
add_executable(test-hdr ${CMAKE_CURRENT_SOURCE_DIR}/test-hdr.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-hdr PRIVATE ${REPO}/src)
target_link_libraries(test-hdr PRIVATE d3d11 dxgi dxguid dwmapi shell32 ole32)

# test-config：对抗性配置文件测试（打到真实 ConfigStore/Json）
#   ⚠ 它是 **B1 时期的诊断工具**：直接读写真实的 %APPDATA%\MacFolder\folders.json
#   ⇒ 不要拿它当门禁（会污染用户配置）。B5 起的配置门禁是下面的 b5-test-config。
add_executable(test-config ${CMAKE_CURRENT_SOURCE_DIR}/test-config.cpp
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-config PRIVATE ${REPO}/src)
target_link_libraries(test-config PRIVATE shell32 ole32 dwmapi)

# ---- B5（2026-10-17）：ConfigStore items[] 往返 ----
# 与 test-config 的区别：**只操作调用方给的独立工作目录**，无副作用，可反复跑、可做门禁 0。
add_executable(b5-test-config ${CMAKE_CURRENT_SOURCE_DIR}/b5-test-config.cpp
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(b5-test-config PRIVATE ${REPO}/src)
target_link_libraries(b5-test-config PRIVATE shell32 ole32 dwmapi)

# ---- B5：条目模型 / 撤销栈 / 拖放处置（纯逻辑，无窗口）----
# 复用的是**产品源码本身**（src/b5/*.cpp），不另写一份 —— 断言与产品同源（KI-102 纪律）。
# 只用 B5 的核心与 config/common，刻意不链 FolderWindow（那要 D2D/窗口，归 --test-widget）。
add_executable(b5-test-core ${CMAKE_CURRENT_SOURCE_DIR}/b5-test-core.cpp
  ${REPO}/src/common/Hotkey.cpp
  ${REPO}/src/b5/ItemModel.cpp
  ${REPO}/src/b5/UndoStack.cpp
  ${REPO}/src/b5/DropPolicy.cpp
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(b5-test-core PRIVATE ${REPO}/src)
target_link_libraries(b5-test-core PRIVATE shell32 ole32 shlwapi dwmapi)

# ---- B5 独立复检：用**真实 OLE 对象**（真 IDataObject → 真 IDropTarget）与**真实磁盘配置**，
#      换角度验证 A2 / A11 / A15 的落盘与拖放契约。与 --test-drop 不共享断言。
add_executable(b5-recheck ${CMAKE_CURRENT_SOURCE_DIR}/b5-recheck.cpp
  ${REPO}/src/b5/ItemModel.cpp
  ${REPO}/src/b5/UndoStack.cpp
  ${REPO}/src/b5/DropPolicy.cpp
  ${REPO}/src/b5/OleDrop.cpp
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(b5-recheck PRIVATE ${REPO}/src)
target_link_libraries(b5-recheck PRIVATE shell32 ole32 shlwapi dwmapi)

# test-format：分辨 ModeDesc 格式 vs 实际纹理格式
add_executable(test-format ${CMAKE_CURRENT_SOURCE_DIR}/test-format.cpp
  ${REPO}/src/probe/DxgiCapture.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-format PRIVATE ${REPO}/src)
target_link_libraries(test-format PRIVATE d3d11 dxgi dxguid dwmapi shell32 ole32)

# test-swap：用非对称颜色证明 HDR 分支 R/B 写反会产生错误读数
add_executable(test-swap ${CMAKE_CURRENT_SOURCE_DIR}/test-swap.cpp
  ${REPO}/src/probe/DxgiCapture.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-swap PRIVATE ${REPO}/src)
target_link_libraries(test-swap PRIVATE d3d11 dxgi dxguid dwmapi shell32 ole32)

# test-lasterror：验证 SingleInstance::Acquire 的 Role 判定是否被遗留 last-error 污染
add_executable(test-lasterror ${CMAKE_CURRENT_SOURCE_DIR}/test-lasterror.cpp
  ${REPO}/src/app/SingleInstance.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-lasterror PRIVATE ${REPO}/src)
target_link_libraries(test-lasterror PRIVATE shell32 ole32 dwmapi)

# test-threadexit：复刻「全局 std::thread 永不 join → 退出时 std::terminate」
add_executable(test-threadexit ${CMAKE_CURRENT_SOURCE_DIR}/test-threadexit.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-threadexit PRIVATE ${REPO}/src)
target_link_libraries(test-threadexit PRIVATE shell32 ole32 dwmapi)

file(GLOB FOLDER_WINDOW_PARTS CONFIGURE_DEPENDS "${REPO}/src/ui/FolderWindow/*.cpp")

# test-mount：验证挂载到桌面层是否会破坏窗口位置（B1 的 l1=PASS 未覆盖）
add_executable(test-mount ${CMAKE_CURRENT_SOURCE_DIR}/test-mount.cpp
  ${REPO}/src/probe/ShellDesktopLayer.cpp
  ${REPO}/src/ui/FolderWindow.cpp
  ${FOLDER_WINDOW_PARTS}
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Dpi.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-mount PRIVATE ${REPO}/src)
target_link_libraries(test-mount PRIVATE shell32 ole32 dwmapi gdi32 user32 shcore)

# test-settle：挂载后位置何时稳定（内部摆回是否被异步覆盖）
add_executable(test-settle ${CMAKE_CURRENT_SOURCE_DIR}/test-settle.cpp
  ${REPO}/src/probe/ShellDesktopLayer.cpp
  ${REPO}/src/ui/FolderWindow.cpp
  ${FOLDER_WINDOW_PARTS}
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Dpi.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-settle PRIVATE ${REPO}/src)
target_link_libraries(test-settle PRIVATE shell32 ole32 dwmapi gdi32 user32 shcore)

# test-ab：诊断"隐藏/显示窗口"的桌面复制 A/B 为什么测不到差异
add_executable(test-ab ${CMAKE_CURRENT_SOURCE_DIR}/test-ab.cpp
  ${REPO}/src/probe/DxgiCapture.cpp
  ${REPO}/src/probe/ShotCapture.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
  ${REPO}/src/common/Dpi.cpp
)
target_include_directories(test-ab PRIVATE ${REPO}/src)
target_link_libraries(test-ab PRIVATE d3d11 dxgi dxguid dwmapi shell32 ole32 windowscodecs shlwapi)

# test-pixel：直接把屏幕像素读回来，验证挂件到底有没有产生可见像素
add_executable(test-pixel ${CMAKE_CURRENT_SOURCE_DIR}/test-pixel.cpp
  ${REPO}/src/probe/DxgiCapture.cpp
  ${REPO}/src/ui/FolderWindow.cpp
  ${FOLDER_WINDOW_PARTS}
  ${REPO}/src/config/ConfigStore.cpp
  ${REPO}/src/common/Json.cpp
  ${REPO}/src/common/Dpi.cpp
  ${REPO}/src/common/Log.cpp
  ${REPO}/src/common/Util.cpp
)
target_include_directories(test-pixel PRIVATE ${REPO}/src)
target_link_libraries(test-pixel PRIVATE d3d11 dxgi dxguid dwmapi shell32 ole32 gdi32 user32 shcore)
