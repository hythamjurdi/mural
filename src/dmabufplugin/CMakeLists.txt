# Mural's linux-dmabuf compositor plugin (version 4, dma-buf feedback) for its wallpaper compositor.
# Needs Qt's private headers (QtWaylandCompositor/QtGui); skipped when they aren't installed.
find_package(Qt6 COMPONENTS WaylandCompositorPrivate GuiPrivate WaylandScannerTools QUIET)
pkg_check_modules(MURAL_DMABUF_DEPS IMPORTED_TARGET egl libdrm wayland-server)
pkg_get_variable(MURAL_WAYLAND_SCANNER wayland-scanner wayland_scanner)
if(NOT TARGET Qt6::WaylandCompositorPrivate OR NOT TARGET Qt6::GuiPrivate OR NOT MURAL_DMABUF_DEPS_FOUND
   OR NOT TARGET Qt6::qtwaylandscanner OR NOT MURAL_WAYLAND_SCANNER)
    message(WARNING "Qt private headers, EGL or libdrm not found: Mural's dmabuf plugin is not built "
                    "(AMD/Intel GPUs with Mesa 25.2+ then render wallpapers on the CPU)")
    return()
endif()

add_library(mural-linux-dmabuf MODULE
    main.cpp
    linuxdmabuf.cpp linuxdmabuf.h
    linuxdmabufclientbufferintegration.cpp linuxdmabufclientbufferintegration.h
    muraldmabufcompat.h)
# Protocol code, generated directly (Qt's CMake helper differs between Qt versions)
set(_xml ${CMAKE_CURRENT_SOURCE_DIR}/linux-dmabuf-v1.xml)
set(_gen ${CMAKE_CURRENT_BINARY_DIR})
add_custom_command(OUTPUT ${_gen}/wayland-linux-dmabuf-v1-server-protocol.h
    COMMAND ${MURAL_WAYLAND_SCANNER} server-header ${_xml} ${_gen}/wayland-linux-dmabuf-v1-server-protocol.h DEPENDS ${_xml})
add_custom_command(OUTPUT ${_gen}/wayland-linux-dmabuf-v1-protocol.c
    COMMAND ${MURAL_WAYLAND_SCANNER} private-code ${_xml} ${_gen}/wayland-linux-dmabuf-v1-protocol.c DEPENDS ${_xml})
add_custom_command(OUTPUT ${_gen}/qwayland-server-linux-dmabuf-v1.h
    COMMAND Qt6::qtwaylandscanner server-header ${_xml} --build-macro=MURAL_DMABUF_BUILD > ${_gen}/qwayland-server-linux-dmabuf-v1.h DEPENDS ${_xml})
add_custom_command(OUTPUT ${_gen}/qwayland-server-linux-dmabuf-v1.cpp
    COMMAND Qt6::qtwaylandscanner server-code ${_xml} --build-macro=MURAL_DMABUF_BUILD > ${_gen}/qwayland-server-linux-dmabuf-v1.cpp DEPENDS ${_xml})
target_sources(mural-linux-dmabuf PRIVATE
    ${_gen}/wayland-linux-dmabuf-v1-server-protocol.h ${_gen}/wayland-linux-dmabuf-v1-protocol.c
    ${_gen}/qwayland-server-linux-dmabuf-v1.h ${_gen}/qwayland-server-linux-dmabuf-v1.cpp)
target_include_directories(mural-linux-dmabuf PRIVATE ${_gen} ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(mural-linux-dmabuf PROPERTIES
    AUTOMOC ON PREFIX "" C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_definitions(mural-linux-dmabuf PRIVATE QT_PLUGIN)
# Qt's own linux-dmabuf plugin has classes of the same names; keep ours to ourselves
target_link_options(mural-linux-dmabuf PRIVATE "-Wl,-Bsymbolic")
target_link_libraries(mural-linux-dmabuf PRIVATE
    Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::OpenGL Qt6::WaylandCompositor Qt6::WaylandCompositorPrivate
    PkgConfig::MURAL_DMABUF_DEPS)
install(TARGETS mural-linux-dmabuf LIBRARY DESTINATION ${QT6_INSTALL_PLUGINS}/wayland-graphics-integration-server)
