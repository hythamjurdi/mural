cmake_minimum_required(VERSION 3.22.1)
project(wescene-renderer)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)


include_directories(SYSTEM third_party)

# Mural: the large third-party sources (glslang, SPIRV-Reflect, miniaudio, nlohmann-json) are not
# kept in the repository. packaging/arch/PKGBUILD downloads them at pinned versions, or run
# scripts/fetch-scene-deps.sh <dir>. Point MURAL_SCENE_DEPS_DIR at that folder.
# Release tarballs (scripts/make-dist.sh) carry them in third_party/scene-deps and need no network.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../scene-deps/glslang")
    set(_mural_deps_default "${CMAKE_CURRENT_SOURCE_DIR}/../scene-deps")
else()
    set(_mural_deps_default "${CMAKE_CURRENT_SOURCE_DIR}/deps")
endif()
set(MURAL_SCENE_DEPS_DIR "${_mural_deps_default}" CACHE PATH "Folder with glslang, SPIRV-Reflect, miniaudio, nlohmann, quickjs")
foreach(dep glslang SPIRV-Reflect miniaudio nlohmann quickjs)
    if(NOT EXISTS "${MURAL_SCENE_DEPS_DIR}/${dep}")
        message(FATAL_ERROR "Scene renderer dependency '${dep}' not found in ${MURAL_SCENE_DEPS_DIR}. Run scripts/fetch-scene-deps.sh ${MURAL_SCENE_DEPS_DIR} or set MURAL_SCENE_DEPS_DIR.")
    endif()
endforeach()
include_directories(SYSTEM ${MURAL_SCENE_DEPS_DIR})

# Mural: Eigen comes from the system (Arch: eigen)
# Any Eigen from 3.3 on works (Arch ships 5.x; its config rejects a "3.3" request)
find_package(Eigen3 REQUIRED NO_MODULE)
if(Eigen3_VERSION VERSION_LESS 3.3)
    message(FATAL_ERROR "Eigen 3.3 or newer is needed (found ${Eigen3_VERSION})")
endif()
link_libraries(Eigen3::Eigen)

add_subdirectory(third_party)
add_subdirectory(src)

option(BUILD_TESTS "Build backend_scene unit tests" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(src/Test)
endif()

if(BUILD_QML)
    find_package(Qt6 COMPONENTS Gui Quick Qml REQUIRED)

    set(CMAKE_AUTOMOC ON) 
    set(CMAKE_AUTORCC ON) 
    set(CMAKE_AUTOUIC ON)

    add_library(${PROJECT_NAME}-qml
    STATIC
        qml_helper/SceneBackend.cpp
        qml_helper/glExtra.cpp
    )
    target_link_libraries(${PROJECT_NAME}-qml
    PUBLIC
        Qt::Quick
        Qt::Gui
        glad
        ${PROJECT_NAME}
    )
    target_include_directories(${PROJECT_NAME}-qml PUBLIC qml_helper third_party)

    set(CMAKE_AUTOMOC OFF) 
    set(CMAKE_AUTORCC OFF) 
    set(CMAKE_AUTOUIC OFF) 
endif()
