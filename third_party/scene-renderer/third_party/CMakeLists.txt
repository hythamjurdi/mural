set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

add_subdirectory(glad)

# Mural: Eigen comes from the system (Arch: eigen), see ../CMakeLists.txt

add_subdirectory(${MURAL_SCENE_DEPS_DIR}/nlohmann ${CMAKE_CURRENT_BINARY_DIR}/nlohmann EXCLUDE_FROM_ALL)

set(SPIRV_REFLECT_STATIC_LIB ON)
set(SPIRV_REFLECT_EXECUTABLE OFF)
set(SPIRV_REFLECT_BUILD_TESTS OFF)
set(SPIRV_REFLECT_INSTALL OFF)
add_subdirectory(${MURAL_SCENE_DEPS_DIR}/SPIRV-Reflect ${CMAKE_CURRENT_BINARY_DIR}/SPIRV-Reflect EXCLUDE_FROM_ALL)

set(GLSLANG_ENABLE_INSTALL OFF)
set(GLSLANG_TESTS OFF)
set(BUILD_EXTERNAL OFF)
set(ENABLE_GLSLANG_BINARIES OFF)
set(ENABLE_HLSL OFF)
set(ENABLE_OPT OFF)
add_subdirectory(${MURAL_SCENE_DEPS_DIR}/glslang ${CMAKE_CURRENT_BINARY_DIR}/glslang EXCLUDE_FROM_ALL)

# Mural: QuickJS runs Wallpaper Engine scene scripts (static library, nothing installed)
set(QJS_ENABLE_INSTALL OFF)
set(QJS_BUILD_LIBC OFF)
set(_mural_shared ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(${MURAL_SCENE_DEPS_DIR}/quickjs ${CMAKE_CURRENT_BINARY_DIR}/quickjs EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS ${_mural_shared})
set_property(TARGET qjs PROPERTY POSITION_INDEPENDENT_CODE ON)
