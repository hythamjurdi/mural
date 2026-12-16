# mural-scene: runs one scene wallpaper with Mural's own build of the scene renderer
# (third_party/scene-renderer, based on wallpaper-engine-kde-plugin's renderer, GPL-2.0).
# This program is licensed GPL-2.0-or-later so it can be combined with that renderer.
set(BUILD_QML ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/scene-renderer ${CMAKE_CURRENT_BINARY_DIR}/scene-renderer)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MURAL_AVFORMAT REQUIRED IMPORTED_TARGET libavformat libavutil)
qt_add_executable(mural-scene main.cpp sandbox.cpp sandbox.h mediawatcher.cpp mediawatcher.h videoscene.cpp videoscene.h)
qt_add_resources(mural-scene "scene_qml" PREFIX "/mural-scene" FILES main.qml)
target_link_libraries(mural-scene PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::DBus Qt6::Network wescene-renderer-qml nlohmann_json PkgConfig::MURAL_AVFORMAT)
set_target_properties(mural-scene PROPERTIES AUTOMOC ON)
install(TARGETS mural-scene RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/mural)
