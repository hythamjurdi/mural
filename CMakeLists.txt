cmake_minimum_required(VERSION 3.21)
project(mural VERSION 0.9.18 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Qml Quick DBus Network Concurrent WaylandCompositor OpenGL)
find_package(Qt6 6.4 COMPONENTS WebEngineQuick)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)

qt_standard_project_setup()
if(COMMAND qt_policy)
    qt_policy(SET QTP0001 OLD)   # keep the resource prefix the code was tested with
endif()
include(GNUInstallDirs)

# Where QML modules go (/usr/lib/qt6/qml on Arch)
if(NOT MURAL_QML_INSTALL_DIR)
    set(MURAL_QML_INSTALL_DIR "${QT6_INSTALL_QML}")
endif()

set(MURAL_PLUGIN_ID "io.github.hythamjurdi.mural")
add_compile_definitions(MURAL_VERSION="${PROJECT_VERSION}")

add_subdirectory(src/qmlmodule)
add_subdirectory(src/dmabufplugin)
add_subdirectory(src/mpvmodule)
if(TARGET Qt6::WebEngineQuick)
    add_subdirectory(src/web)
else()
    message(WARNING "Qt6 WebEngineQuick not found: mural-web (web wallpapers) will not be built")
endif()
add_subdirectory(src/app)
add_subdirectory(src/scene)

# Plasma wallpaper package
install(DIRECTORY plasma/wallpaper/${MURAL_PLUGIN_ID}
        DESTINATION ${CMAKE_INSTALL_DATADIR}/plasma/wallpapers)

install(PROGRAMS scripts/muralctl scripts/mural-rescue DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/io.github.hythamjurdi.mural.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/io.github.hythamjurdi.mural.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
