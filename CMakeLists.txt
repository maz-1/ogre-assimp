cmake_minimum_required(VERSION 3.16)

project(Ogre_Assimp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_DEBUG_POSTFIX)
    set(CMAKE_DEBUG_POSTFIX "_d")
endif()

option(Ogre_Assimp_STATIC "Build static library" OFF)
option(Ogre_Assimp_BUILD_TESTS "Build automated tests" ON)
option(Ogre_Assimp_BUILD_SAMPLES "Build sample applications" OFF)

# Help FindOGRE.cmake locate OGRE-Next in CMAKE_PREFIX_PATH / vcpkg / OGRE_HOME
foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
    if(EXISTS "${_prefix}/share/ogre-next/FindOGRE.cmake")
        list(APPEND CMAKE_MODULE_PATH "${_prefix}/share/ogre-next")
        if(NOT DEFINED ENV{OGRE_HOME})
            set(ENV{OGRE_HOME} "${_prefix}")
        endif()
    endif()
    if(EXISTS "${_prefix}/CMake/FindOGRE.cmake")
        list(APPEND CMAKE_MODULE_PATH "${_prefix}/CMake")
    endif()
endforeach()

if(DEFINED ENV{OGRE_HOME})
    if(EXISTS "$ENV{OGRE_HOME}/share/ogre-next/FindOGRE.cmake")
        list(APPEND CMAKE_MODULE_PATH "$ENV{OGRE_HOME}/share/ogre-next")
    elseif(EXISTS "$ENV{OGRE_HOME}/CMake/FindOGRE.cmake")
        list(APPEND CMAKE_MODULE_PATH "$ENV{OGRE_HOME}/CMake")
    endif()
endif()

# Help FindOGRE.cmake locate vcpkg manual-link OgreNextMain and debug libs
foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
    if(EXISTS "${_prefix}/lib/manual-link")
        list(APPEND CMAKE_LIBRARY_PATH "${_prefix}/lib/manual-link" "${_prefix}/lib")
    endif()
    if(EXISTS "${_prefix}/debug/lib/manual-link")
        list(APPEND CMAKE_LIBRARY_PATH "${_prefix}/debug/lib/manual-link" "${_prefix}/debug/lib")
    endif()
endforeach()
if(DEFINED ENV{OGRE_HOME})
    if(EXISTS "$ENV{OGRE_HOME}/lib/manual-link")
        list(APPEND CMAKE_LIBRARY_PATH "$ENV{OGRE_HOME}/lib/manual-link" "$ENV{OGRE_HOME}/lib")
    endif()
    if(EXISTS "$ENV{OGRE_HOME}/debug/lib/manual-link")
        list(APPEND CMAKE_LIBRARY_PATH "$ENV{OGRE_HOME}/debug/lib/manual-link" "$ENV{OGRE_HOME}/debug/lib")
    endif()
endif()

if(Ogre_Assimp_STATIC)
    set(OGRE_STATIC TRUE)
endif()

find_package(OGRE REQUIRED)
find_package(assimp CONFIG REQUIRED)

set(OGRE_ASSIMP_HLMS_INCLUDE_DIRS "")
foreach(_inc IN LISTS OGRE_INCLUDE_DIR)
    if(EXISTS "${_inc}/Hlms/Common")
        list(APPEND OGRE_ASSIMP_HLMS_INCLUDE_DIRS "${_inc}/Hlms/Common")
    endif()
    if(EXISTS "${_inc}/Hlms/Pbs")
        list(APPEND OGRE_ASSIMP_HLMS_INCLUDE_DIRS "${_inc}/Hlms/Pbs")
    endif()
endforeach()
if(DEFINED OGRE_HlmsPbs_INCLUDE_DIRS)
    list(APPEND OGRE_ASSIMP_HLMS_INCLUDE_DIRS ${OGRE_HlmsPbs_INCLUDE_DIRS})
endif()
list(REMOVE_DUPLICATES OGRE_ASSIMP_HLMS_INCLUDE_DIRS)

if(Ogre_Assimp_STATIC)
    set(Ogre_Assimp_LIB_TYPE STATIC)
    set(Ogre_Assimp_LIB_SUFFIX "Static")
else()
    set(Ogre_Assimp_LIB_TYPE SHARED)
    set(Ogre_Assimp_LIB_SUFFIX "")
endif()

set(Ogre_Assimp_PUBLIC_HEADERS
    include/Ogre_Assimp.hpp
    include/Ogre_Assimp_DLL.hpp
    include/Ogre_Assimp_OgrePlugin.hpp
)

set(Ogre_Assimp_SOURCES
    src/Ogre_Assimp.cpp
    src/Ogre_Assimp_OgrePlugin.cpp
    src/Ogre_Assimp_common.cpp
    src/Ogre_Assimp_sceneAnalysis.cpp
    src/Ogre_Assimp_texturePool.cpp
    src/Ogre_Assimp_textureImporter.cpp
    src/Ogre_Assimp_materialLoader.cpp
    src/Ogre_Assimp_skeletonImporter.cpp
    src/Ogre_Assimp_modelConverter.cpp
    src/private_headers/Ogre_Assimp_common.hpp
    src/private_headers/Ogre_Assimp_scopeExit.hpp
    src/private_headers/Ogre_Assimp_sceneAnalysis.hpp
    src/private_headers/Ogre_Assimp_texturePool.hpp
    src/private_headers/Ogre_Assimp_textureImporter.hpp
    src/private_headers/Ogre_Assimp_materialLoader.hpp
    src/private_headers/Ogre_Assimp_skeletonImporter.hpp
    src/private_headers/Ogre_Assimp_modelConverter.hpp
)

add_library(${PROJECT_NAME} ${Ogre_Assimp_LIB_TYPE}
    ${Ogre_Assimp_PUBLIC_HEADERS}
    ${Ogre_Assimp_SOURCES}
)
add_library(Ogre_Assimp::Ogre_Assimp ALIAS ${PROJECT_NAME})

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME "${PROJECT_NAME}${Ogre_Assimp_LIB_SUFFIX}"
    EXPORT_NAME Ogre_Assimp
)

if(Ogre_Assimp_STATIC)
    target_compile_definitions(${PROJECT_NAME} PUBLIC Ogre_Assimp_STATIC)
else()
    target_compile_definitions(${PROJECT_NAME} PRIVATE Ogre_Assimp_DLL_EXPORT_CONFIG_ON)
endif()

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W3 /utf-8)
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

target_include_directories(${PROJECT_NAME}
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
        ${OGRE_INCLUDE_DIR}
        ${OGRE_ASSIMP_HLMS_INCLUDE_DIRS}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/private_headers
)

target_link_libraries(${PROJECT_NAME}
    PUBLIC
        ${OGRE_LIBRARIES}
        ${OGRE_HlmsPbs_LIBRARY}
    PRIVATE
        assimp::assimp
)

if(Ogre_Assimp_BUILD_SAMPLES)
    add_subdirectory(Samples)
endif()

if(Ogre_Assimp_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(FILES ${Ogre_Assimp_PUBLIC_HEADERS}
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(TARGETS ${PROJECT_NAME}
    EXPORT Ogre_AssimpTargets
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)

install(EXPORT Ogre_AssimpTargets
    FILE Ogre_AssimpTargets.cmake
    NAMESPACE Ogre_Assimp::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Ogre_Assimp"
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/CMake/Ogre_AssimpConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/Ogre_AssimpConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Ogre_Assimp"
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/Ogre_AssimpConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/Ogre_AssimpConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/Ogre_AssimpConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Ogre_Assimp"
)
