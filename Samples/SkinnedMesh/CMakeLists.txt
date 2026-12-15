add_executable(Sample_SkinnedMesh main.cpp)

target_include_directories(Sample_SkinnedMesh PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../Common"
)

target_link_libraries(Sample_SkinnedMesh PRIVATE
    Ogre_Assimp::Ogre_Assimp
)

target_compile_definitions(Sample_SkinnedMesh PRIVATE
    "OGRE_ASSIMP_PLUGIN_PATH=\"$<TARGET_FILE:Ogre_Assimp>\""
    "OGRE_RENDERSYSTEM_DIR=\"$<IF:$<CONFIG:Debug>,${OGRE_ASSIMP_PLUGIN_DIR_DEBUG},${OGRE_ASSIMP_PLUGIN_DIR_RELEASE}>\""
    "OGRE_NEXT_MEDIA_DIR=\"${OGRE_ASSIMP_MEDIA_DIR}\""
)

set_target_properties(Sample_SkinnedMesh PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

if(MSVC)
    target_compile_options(Sample_SkinnedMesh PRIVATE /utf-8)
    target_compile_definitions(Sample_SkinnedMesh PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
