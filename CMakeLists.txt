cmake_minimum_required(VERSION 3.16)

# macOS 最低支持版本 12.0 (Monterey)，兼容 12/13/14/15。
# 必须在 project()/enable_language() 之前设置，编译器检查与所有目标才会
# 使用该部署目标；CI 使用的 Qt 6.8.3 官方二进制同样以 macOS 12 为下限。
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS deployment target")
    set(CMAKE_OSX_DEPLOYMENT_TARGET_MAX "27.0" CACHE STRING "Maximum macOS deployment target")
endif()

project(Beacon VERSION 1.0.5 LANGUAGES CXX)

# 启用 C 语言支持（用于编译自解压 launcher）
enable_language(C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Windows 下禁用 min/max 宏定义，避免与 std::min/std::max 冲突
if(WIN32)
    add_compile_definitions(NOMINMAX)
endif()

include(GNUInstallDirs)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Network Quick Qml QuickControls2 QuickDialogs2 Svg Widgets)
find_package(ZLIB QUIET)

# Qt 6.5+ qml import-scanner embeds the standard Qt modules' qmldir/type-info
# as resources (qrc:/qt-project.org/imports), which shadow the installed Qt's
# qml dir in the engine's import path order and leave the native module plugins
# unresolvable. Bake in the install qml dir so the runtime can prepend it as a
# disk fallback that actually carries the plugin DLLs.
get_filename_component(QT6_QML_INSTALL_DIR "${Qt6_DIR}/../../.." ABSOLUTE)
set(QT6_QML_INSTALL_DIR "${QT6_QML_INSTALL_DIR}/qml")

set(KERNEL_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minecraft-launcher-kernel")

set(KERNEL_SRC
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_str.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_path.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_log.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_hash.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_http.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_i18n.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_zip.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_download.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_download_qt.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_version.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_library.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_manifest.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_mod.cpp
    ${KERNEL_SRC_DIR}/libmcbase/src/mc_search.cpp
    ${KERNEL_SRC_DIR}/login/private/mc_auth.cpp
    ${KERNEL_SRC_DIR}/login/private/mc_auth_msa.cpp
    ${KERNEL_SRC_DIR}/mcjava/private/mc_java.cpp
    ${KERNEL_SRC_DIR}/downloader/private/mc_asset.cpp
    ${KERNEL_SRC_DIR}/downloader/private/mc_java_dl.cpp
)

set(KERNEL_INCLUDES
    ${KERNEL_SRC_DIR}/libmcbase/include
    ${KERNEL_SRC_DIR}/login/private/include
    ${KERNEL_SRC_DIR}/mcjava/private/include
    ${KERNEL_SRC_DIR}/downloader/private/include
)

set(MANAGER_SRC
    src/cpp/main.cpp
    src/cpp/KernelBridge.h
    src/cpp/KernelBridge.cpp
    src/kernel/managers/VersionManager.h
    src/kernel/managers/VersionManager.cpp
    src/kernel/managers/DownloadManager.h
    src/kernel/managers/DownloadManager.cpp
    src/kernel/managers/DownloadWorker.h
    src/kernel/managers/DownloadWorker.cpp
  src/kernel/managers/JavaDownloadWorker.h
  src/kernel/managers/JavaDownloadWorker.cpp
  src/kernel/managers/LauncherMemoryOptimizer.h
  src/kernel/managers/LauncherMemoryOptimizer.cpp
  src/kernel/managers/LegacyJavaManifestFetcher.h
  src/kernel/managers/LegacyJavaManifestFetcher.cpp
    src/kernel/managers/AuthManager.h
    src/kernel/managers/AuthManager.cpp
    src/kernel/managers/JavaManager.h
    src/kernel/managers/JavaManager.cpp
    src/kernel/managers/ModManager.h
    src/kernel/managers/ModManager.cpp
    src/kernel/managers/ModpackManager.h
    src/kernel/managers/ModpackManager.cpp
    src/kernel/managers/InstallManager.h
    src/kernel/managers/InstallManager.cpp
    src/kernel/managers/LaunchManager.h
    src/kernel/managers/LaunchManager.cpp
    src/kernel/managers/InstanceManager.h
    src/kernel/managers/InstanceManager.cpp
    src/kernel/managers/SettingsManager.h
    src/kernel/managers/SettingsManager.cpp
    src/kernel/managers/SkinManager.h
    src/kernel/managers/SkinManager.cpp
    src/kernel/managers/I18nManager.h
    src/kernel/managers/I18nManager.cpp
    src/kernel/managers/SearchManager.h
    src/kernel/managers/SearchManager.cpp
    src/kernel/platform/WindowEffects.h
    src/kernel/platform/WindowEffects.cpp
    src/cpp/VersionGroupModel.h
    src/cpp/VersionGroupModel.cpp
    resources/qml.qrc
)

if(WIN32)
    list(APPEND MANAGER_SRC resources/app.rc)
elseif(APPLE)
    # Bundle icon used by Dock / Finder / LS. Packaged as ICNS (Apple's native
    # container); QML/AppIcon.qml already falls back to the SVG for in-app use.
    list(APPEND MANAGER_SRC resources/app.icns)
endif()

add_library(libmckernel STATIC ${KERNEL_SRC})
target_include_directories(libmckernel PUBLIC ${KERNEL_INCLUDES})
target_link_libraries(libmckernel PUBLIC Qt6::Core Qt6::Network Qt6::Gui)
if(ZLIB_FOUND)
    target_link_libraries(libmckernel PUBLIC ZLIB::ZLIB)
endif()
target_compile_definitions(libmckernel PRIVATE QT_DISABLE_DEPRECATED_BEFORE=0x060000)

if(WIN32)
    qt_add_executable(Beacon WIN32 ${MANAGER_SRC})
elseif(APPLE)
    qt_add_executable(Beacon MACOSX_BUNDLE ${MANAGER_SRC})
    set_target_properties(Beacon PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.beacon.launcher"
        MACOSX_BUNDLE_BUNDLE_NAME "Beacon"
        MACOSX_BUNDLE_BUNDLE_VERSION "1.0.5"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.5"
        MACOSX_BUNDLE_ICON_FILE "app.icns")
else()
    qt_add_executable(Beacon ${MANAGER_SRC})
endif()
target_include_directories(Beacon PRIVATE
    ${KERNEL_INCLUDES}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/managers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/platform
)
set_target_properties(Beacon PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_link_libraries(Beacon PRIVATE
    libmckernel
    Qt6::Quick
    Qt6::Qml
    Qt6::QuickControls2
    Qt6::QuickDialogs2
    Qt6::Svg
    Qt6::Widgets
)
if(ZLIB_FOUND)
    target_link_libraries(Beacon PRIVATE ZLIB::ZLIB)
else()
    # MinGW/macOS ship zlib, Windows (MSVC) links against the system zlib via
    # the 'z' library (zlib1.dll) provided by the Windows SDK.
    target_link_libraries(Beacon PRIVATE z)
endif()

set(QML_SOURCES
    src/qml/main.qml
    src/qml/theme/AppTheme.qml
    src/qml/pages/LaunchPage.qml
    src/qml/pages/InstancesPage.qml
    src/qml/pages/DownloadPage.qml
    src/qml/pages/SettingsPage.qml
    src/qml/pages/ToolsPage.qml
    src/qml/pages/InstanceSettingsPage.qml
    src/qml/pages/LogViewerPage.qml
    src/qml/components/AppIcon.qml
    src/qml/components/DownloadCard.qml
    src/qml/components/DownloadDialog.qml
    src/qml/components/DownloadStatusPanel.qml
    src/qml/components/ModsSearchPage.qml
    src/qml/components/ModDetailPage.qml
    src/qml/components/ModDownloadDialog.qml
    src/qml/components/ModpackSearchPage.qml
    src/qml/components/ModpackDetailPage.qml
    src/qml/components/ModpackInstallDialog.qml
    src/qml/components/SearchResourcePage.qml
    src/qml/components/SearchResultDetailPage.qml
    src/qml/components/SearchDownloadDialog.qml
    src/qml/components/OverlayScrollBar.qml
    src/qml/components/UpdatePopup.qml
    src/qml/components/UpdateInstallDialog.qml
    src/qml/components/Toast.qml
    src/qml/components/CrashDialog.qml
    src/qml/components/ChangelogDialog.qml
)

# Preserve the qrc:/qml/... resource layout so runtime URLs stay unchanged
foreach(_qml_src IN LISTS QML_SOURCES)
    file(RELATIVE_PATH _qml_alias
        "${CMAKE_CURRENT_SOURCE_DIR}/src/qml" "${CMAKE_CURRENT_SOURCE_DIR}/${_qml_src}")
    set_source_files_properties(${_qml_src} PROPERTIES QT_RESOURCE_ALIAS "${_qml_alias}")
endforeach()

# Qt's qml module generator defaults to "<binary_dir>/<URI>", i.e. build/Beacon,
# which collides with the Linux executable named "Beacon" (Windows uses
# Beacon.exe so it never noticed). Relocate the module output under build/qml;
# Qt adds the new location to the qmlcachegen/qmllint import paths itself.
set(QT_QML_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml")

# AOT-compile QML into the executable on Windows where qmlcachegen can
# resolve our context properties at cache-build time. On Linux (Qt 6.8) the
# cache generator cannot resolve kernel/Theme/I18n context properties and
# emits an infinite-loop fallback (loadScopeObjectPropertyLookup never
# returns true), causing a segfault + CPU spin on startup. Runtime loading
# works fine on both platforms since the engine resolves them dynamically.
# NO_CACHEGEN disables qmlcachegen but keeps QML resource embedding.
set(_qml_files QML_FILES ${QML_SOURCES})
if(LINUX_NO_CACHEGEN)
    list(APPEND _qml_files NO_CACHEGEN)
endif()

qt_add_qml_module(Beacon
    URI "Beacon"
    VERSION 1.0
    RESOURCE_PREFIX "/qml"
    NO_RESOURCE_TARGET_PATH
    NO_LINT
    ${_qml_files}
)

# Pass the installed Qt qml dir (see the comment near find_package) to main.cpp.
target_compile_definitions(Beacon PRIVATE
    QT6_QML_INSTALL_DIR="${QT6_QML_INSTALL_DIR}"
)

# Baked-in kernel version: the full git commit hash of the bundled kernel,
# written to kernel_version inside the kernel directory at clone time.
# Shown in Settings → About.  Falls back to "unknown" when the file is absent
# (e.g. an old checkout that predates this mechanism).
# NOTE: the kernel ships a .gitignore ignoring *.txt, so the marker file must
# NOT use a .txt extension or it gets silently dropped from commits and CI.
set(_KERNEL_VER_FILE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minecraft-launcher-kernel/kernel_version")
if(EXISTS "${_KERNEL_VER_FILE}")
    file(READ "${_KERNEL_VER_FILE}" _KERNEL_GIT_HASH)
    string(STRIP "${_KERNEL_GIT_HASH}" _KERNEL_GIT_HASH)
    # Show the short (first 8 chars) form in the UI; keep the full hash in the
    # compile definition so it's also available to diagnostics if needed.
    string(SUBSTRING "${_KERNEL_GIT_HASH}" 0 8 _KERNEL_GIT_HASH_SHORT)
    target_compile_definitions(Beacon PRIVATE
        KERNEL_GIT_HASH="${_KERNEL_GIT_HASH}"
        KERNEL_GIT_HASH_SHORT="${_KERNEL_GIT_HASH_SHORT}"
    )
    message(STATUS "Beacon: kernel version = ${_KERNEL_GIT_HASH_SHORT}")
else()
    message(WARNING "Beacon: kernel_version not found; kernel version will show as 'unknown'")
endif()

# Copy mirrors.json to build directory (only when present; CI runners may not have it)
set(_MIRRORS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minecraft-launcher-kernel/mirrors.json")
if(EXISTS "${_MIRRORS}")
    add_custom_command(TARGET Beacon POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_MIRRORS}"
            "$<TARGET_FILE_DIR:Beacon>/mirrors.json"
        COMMENT "Copying mirrors.json to build directory"
    )
    install(FILES "${_MIRRORS}"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/beacon
    )
endif()

# ---- Install rules (Linux/macOS packaging) ----
install(TARGETS Beacon
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(FILES "${_MIRRORS}"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/beacon
)

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/Untitled.svg"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    RENAME io.github.fuqicn.beacon.svg
)

if(UNIX AND NOT APPLE)
    # Desktop entry for distro packages (deb/rpm/arch all consume this via
    # `cmake --install`, keeping the packaging declarations thin).
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/io.github.fuqicn.beacon.desktop"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

    # Version marker consumed by the in-app updater on Linux.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version.txt" "${PROJECT_VERSION}\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/version.txt"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/beacon)
endif()

# 自解压 launcher：纯 C 实现，嵌入 beacon.zip 作为资源
# 在 Windows 上构建，输出到 packaging/ 目录供 pack.py 打包
if(WIN32)
    set(LAUNCHER_SRC "${CMAKE_CURRENT_SOURCE_DIR}/packaging/main.c")
    set(LAUNCHER_RC  "${CMAKE_CURRENT_SOURCE_DIR}/packaging/beacon.rc")
    set(LAUNCHER_ICO "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico")

    # 创建 launcher 可执行文件（C 语言）
    add_executable(BeaconLauncher WIN32 ${LAUNCHER_SRC} ${LAUNCHER_RC})
    target_link_libraries(BeaconLauncher PRIVATE
        shell32
        user32
        gdi32
        comctl32
        dwmapi
    )
    target_compile_definitions(BeaconLauncher PRIVATE
        WIN32
        _WINDOWS
        NDEBUG
    )
    # 设置输出到 packaging 目录，避免与主程序混淆
    set_target_properties(BeaconLauncher PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/packaging"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/packaging"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/packaging"
    )
endif()
