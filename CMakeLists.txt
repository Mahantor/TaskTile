cmake_minimum_required(VERSION 3.25)
project(TaskTile VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT MSVC)
  message(FATAL_ERROR "TaskTile targets MSVC (Windows 11 x64).")
endif()

# Static CRT => no Visual C++ redistributable needed on the target machine.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc /MP /wd4100)

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# ---------------------------------------------------------------- core library
add_library(tt_core STATIC
  src/common/Util.cpp
  src/core/AppEntry.cpp
  src/storage/SettingsJson.cpp
  src/storage/AppsJson.cpp
  src/storage/DataStore.cpp
)
target_include_directories(tt_core PUBLIC
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/third_party"
)
target_link_libraries(tt_core PUBLIC shell32 ole32 uuid shlwapi advapi32)

# ----------------------------------------------------------------- application
option(TASKTILE_BUILD_APP "Build the TaskTile executable" ON)
if(TASKTILE_BUILD_APP)
add_executable(TaskTile WIN32
  src/main.cpp
  src/app/Application.cpp
  src/platform/Theme.cpp
  src/platform/IconStore.cpp
  src/platform/ShellLaunch.cpp
  src/platform/TaskbarButton.cpp
  src/platform/TaskbarMonitor.cpp
  src/platform/TaskbarPin.cpp
  src/platform/PinThroughShell.cpp
  src/platform/TaskbarPinManager.cpp
  src/platform/StartupRegistrar.cpp
  src/platform/SingleInstance.cpp
  src/platform/FullscreenWatcher.cpp
  src/platform/DropTarget.cpp
  src/ui/Gfx.cpp
  src/ui/TileWindow.cpp
  src/ui/LauncherWindow.cpp
  src/ui/Pager.cpp
  src/ui/SettingsWindow.cpp
  src/ui/Menus.cpp
  src/ui/Glyphs.cpp
  resources/tasktile.rc
)
target_link_libraries(TaskTile PRIVATE tt_core
  d2d1 dwrite windowscodecs dwmapi uxtheme comctl32 comdlg32 user32 gdi32 msimg32 version propsys
  uiautomationcore
  # C++/WinRT: Windows.UI.Shell.TaskbarManager (the supported pin request)
  WindowsApp)
# Embedded application manifest (DPI awareness, common controls, asInvoker).
target_link_options(TaskTile PRIVATE
  "/MANIFESTINPUT:${CMAKE_SOURCE_DIR}/resources/tasktile.manifest")
target_compile_options(TaskTile PRIVATE /W4)
set_target_properties(TaskTile PROPERTIES OUTPUT_NAME "TaskTile")
endif()

# ------------------------------------------------------------------- test suite
add_executable(TaskTileTests
  tests/test_main.cpp
  tests/test_settings.cpp
  tests/test_panel_geometry.cpp
  tests/test_applist.cpp
  tests/test_storage.cpp
)
target_link_libraries(TaskTileTests PRIVATE tt_core)
target_include_directories(TaskTileTests PRIVATE "${CMAKE_SOURCE_DIR}/tests")

enable_testing()
add_test(NAME unit COMMAND TaskTileTests)

install(TARGETS TaskTile RUNTIME DESTINATION .)
