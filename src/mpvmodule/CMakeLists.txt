# Optional in-process video fallback. Kept in its own module so plasmashell only loads
# libmpv (and ffmpeg) when the user actually selects "In-process video".
qt_add_library(muralmpvplugin MODULE)
qt_add_qml_module(muralmpvplugin
    URI io.github.hythamjurdi.mural.mpv
    VERSION 1.0
    PLUGIN_TARGET muralmpvplugin
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/mpv
    SOURCES mpvitem.h mpvitem.cpp
)
target_link_libraries(muralmpvplugin PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::OpenGL PkgConfig::MPV)
set(_qmldest ${MURAL_QML_INSTALL_DIR}/io/github/hythamjurdi/mural/mpv)
install(TARGETS muralmpvplugin LIBRARY DESTINATION ${_qmldest})
install(FILES
    ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/mpv/qmldir
    ${CMAKE_BINARY_DIR}/qml/io/github/hythamjurdi/mural/mpv/muralmpvplugin.qmltypes
    DESTINATION ${_qmldest})
