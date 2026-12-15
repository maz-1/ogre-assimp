# Detect OGRE runtime plugins and Media directory for test execution
set(_ogre_search_roots "")
foreach(_p IN LISTS CMAKE_PREFIX_PATH)
    list(APPEND _ogre_search_roots "${_p}")
endforeach()
if(DEFINED ENV{OGRE_HOME})
    list(APPEND _ogre_search_roots "$ENV{OGRE_HOME}")
endif()
if(OGRE_HlmsPbs_LIBRARY)
    get_filename_component(_pbs_dir "${OGRE_HlmsPbs_LIBRARY}" DIRECTORY)
    get_filename_component(_pbs_parent "${_pbs_dir}" DIRECTORY)
    list(APPEND _ogre_search_roots "${_pbs_parent}")
    get_filename_component(_pbs_grandparent "${_pbs_parent}" DIRECTORY)
    list(APPEND _ogre_search_roots "${_pbs_grandparent}")
endif()

set(_test_bin_release "${OGRE_ASSIMP_PLUGIN_DIR_RELEASE}")
set(_test_bin_debug "${OGRE_ASSIMP_PLUGIN_DIR_DEBUG}")
set(_test_media_dir "${OGRE_ASSIMP_MEDIA_DIR}")

foreach(_root IN LISTS _ogre_search_roots)
    if(NOT _test_bin_release AND EXISTS "${_root}/bin/RenderSystem_Direct3D11.dll")
        set(_test_bin_release "${_root}/bin")
    elseif(NOT _test_bin_release AND EXISTS "${_root}/bin/RenderSystem_GL3Plus.dll")
        set(_test_bin_release "${_root}/bin")
    endif()
    if(NOT _test_bin_debug AND EXISTS "${_root}/debug/bin/RenderSystem_Direct3D11_d.dll")
        set(_test_bin_debug "${_root}/debug/bin")
    endif()
    if(NOT _test_media_dir AND EXISTS "${_root}/share/ogre-next/Media/Hlms/Pbs")
        set(_test_media_dir "${_root}/share/ogre-next/Media")
    elseif(NOT _test_media_dir AND EXISTS "${_root}/Media/Hlms/Pbs")
        set(_test_media_dir "${_root}/Media")
    endif()
endforeach()

if(NOT _test_bin_debug)
    set(_test_bin_debug "${_test_bin_release}")
endif()

add_executable(test_ogre_assimp test_ogre_assimp.cpp)

target_include_directories(test_ogre_assimp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../Samples/Common"
)

target_link_libraries(test_ogre_assimp PRIVATE
    Ogre_Assimp::Ogre_Assimp
)

target_compile_definitions(test_ogre_assimp PRIVATE
    "OGRE_ASSIMP_PLUGIN_PATH=\"$<TARGET_FILE:Ogre_Assimp>\""
    "OGRE_RENDERSYSTEM_DIR=\"$<IF:$<CONFIG:Debug>,${_test_bin_debug},${_test_bin_release}>\""
    "OGRE_NEXT_MEDIA_DIR=\"${_test_media_dir}\""
    "OGRE_ASSIMP_SOURCE_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}/..\""
    "OGRE_ASSIMP_TEST_BUILD_DIR=\"${CMAKE_CURRENT_BINARY_DIR}\""
)

set_target_properties(test_ogre_assimp PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

if(MSVC)
    target_compile_options(test_ogre_assimp PRIVATE /utf-8)
    target_compile_definitions(test_ogre_assimp PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

add_test(NAME test_ogre_assimp COMMAND $<TARGET_FILE:test_ogre_assimp>)

if(WIN32)
    set(_ogre_runtime_dir "$<IF:$<CONFIG:Debug>,${_test_bin_debug},${_test_bin_release}>")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.22")
        set_tests_properties(test_ogre_assimp PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Ogre_Assimp>;PATH=path_list_prepend:${_ogre_runtime_dir}"
        )
    else()
        string(REPLACE ";" "\\;" _escaped_env_path "$ENV{PATH}")
        set_tests_properties(test_ogre_assimp PROPERTIES
            ENVIRONMENT "PATH=$<TARGET_FILE_DIR:Ogre_Assimp>\;${_ogre_runtime_dir}\;${_escaped_env_path}"
        )
    endif()
endif()
