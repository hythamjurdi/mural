qt_add_executable(mural-web main.cpp ../scene/mediawatcher.cpp ../scene/mediawatcher.h)
target_include_directories(mural-web PRIVATE ../scene)
qt_add_resources(mural-web "web_qml" PREFIX "/mural-web" FILES main.qml)
target_link_libraries(mural-web PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::WebEngineCore Qt6::WebEngineQuick Qt6::DBus Qt6::Network)
set_target_properties(mural-web PROPERTIES AUTOMOC ON)
# Helper binary: not on PATH, the plugin finds it in /usr/lib/mural
install(TARGETS mural-web RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/mural)
