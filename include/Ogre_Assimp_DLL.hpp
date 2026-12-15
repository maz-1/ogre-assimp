#pragma once

#if defined(Ogre_Assimp_STATIC)
#    define Ogre_Assimp_EXPORT
#elif defined(_WIN32)
#    if defined(Ogre_Assimp_DLL_EXPORT_CONFIG_ON)
#        define Ogre_Assimp_EXPORT __declspec(dllexport)
#    else
#        define Ogre_Assimp_EXPORT __declspec(dllimport)
#    endif
#elif defined(__GNUC__) || defined(__clang__)
#    define Ogre_Assimp_EXPORT __attribute__((visibility("default")))
#else
#    define Ogre_Assimp_EXPORT
#endif
