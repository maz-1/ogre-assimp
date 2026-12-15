add_executable(Sample_LoadMesh main.cpp)

target_include_directories(Sample_LoadMesh PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../Common"
)

target_link_libraries(Sample_LoadMesh PRIVATE
    Ogre_Assimp::Ogre_Assimp
)

target_compile_definitions(Sample_LoadMesh PRIVATE
    "OGRE_ASSIMP_PLUGIN_PATH=\"$<TARGET_FILE:Ogre_Assimp>\""
    "OGRE_RENDERSYSTEM_DIR=\"$<IF:$<CONFIG:Debug>,${OGRE_ASSIMP_PLUGIN_DIR_DEBUG},${OGRE_ASSIMP_PLUGIN_DIR_RELEASE}>\""
    "OGRE_NEXT_MEDIA_DIR=\"${OGRE_ASSIMP_MEDIA_DIR}\""
)

set_target_properties(Sample_LoadMesh PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

if(MSVC)
    target_compile_options(Sample_LoadMesh PRIVATE /utf-8)
    target_compile_definitions(Sample_LoadMesh PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
