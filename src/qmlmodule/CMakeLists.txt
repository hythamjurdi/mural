set(MURAL_LIBEXEC_DIR "${CMAKE_INSTALL_FULL_LIBDIR}/mural")

qt_add_library(muralplugin MODULE)

# wl_drm protocol (device announcement for NVIDIA / Mesa clients)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(_drm_xml ${CMAKE_SOURCE_DIR}/protocols/wayland-drm.xml)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-server-protocol.h ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-protocol.c
    COMMAND ${WAYLAND_SCANNER} server-header ${_drm_xml} ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-server-protocol.h
    COMMAND ${WAYLAND_SCANNER} private-code ${_drm_xml} ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-protocol.c
    DEPENDS ${_drm_xml})
enable_language(C)
target_sources(muralplugin PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-server-protocol.h ${CMAKE_CURRENT_BINARY_DIR}/wayland-drm-protocol.c)
target_include_directories(muralplugin PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

file(GLOB MURAL_QML_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
foreach(f ${MURAL_QML_FILES})
    get_filename_component(n ${f} NAME)
    set_source_files_properties(${f} PROPERTIES QT_RESOURCE_ALIAS ${n})
endforeach()

qt_add_qml_module(muralplugin
    URI io.github.hythamjurdi.mural
    VERSION 1.0
    PLUGIN_TARGET muralplugin
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural
    SOURCES
        steampaths.h steampaths.cpp
        muralconfig.h muralconfig.cpp secretstore.h secretstore.cpp
        projectinfo.h projectinfo.cpp
        library.h library.cpp
        memoryprobe.h memoryprobe.cpp
        renderer.h renderer.cpp
        frameclock.h frameclock.cpp
        systemstate.h systemstate.cpp
        muralservice.h muralservice.cpp
        muralremote.h muralremote.cpp
        workshop.h workshop.cpp
        mural.h mural.cpp
        drmglobal.h drmglobal.cpp
    QML_FILES ${MURAL_QML_FILES}
)

target_compile_definitions(muralplugin PRIVATE MURAL_LIBEXEC_DIR="${MURAL_LIBEXEC_DIR}")
target_link_libraries(muralplugin PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::DBus Qt6::Network Qt6::Concurrent
    Qt6::WaylandCompositor PkgConfig::WAYLAND_SERVER ${CMAKE_DL_LIBS})

set(_qmldest ${MURAL_QML_INSTALL_DIR}/io/github/hythamjurdi/mural)
install(TARGETS muralplugin LIBRARY DESTINATION ${_qmldest})
install(FILES
    ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/qmldir
    ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/muralplugin.qmltypes
    DESTINATION ${_qmldest})
install(DIRECTORY ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/
    DESTINATION ${_qmldest} FILES_MATCHING PATTERN "*.qml")
