#include "SamplesCommon.h"
#include <Ogre_Assimp.hpp>
#include <Ogre_Assimp_OgrePlugin.hpp>

#include <iostream>
#include <string>

int main(int argc, char** argv)
{
    if(argc < 2)
    {
        std::cout << "Usage: Sample_LoadMesh <path-to-model>\n";
        return 0;
    }

    OgreAssimpSamples::OgreSampleContext ctx;
    if(!ctx.init("Ogre_Assimp Sample - LoadMesh", false, 1280, 720, "sample_load_mesh.log"))
        return 1;

    ctx.root->loadPlugin(OGRE_ASSIMP_PLUGIN_PATH, false, nullptr);
    auto* accessor = Ogre_Assimp::assimpPluginAccessor::findPlugin();
    if(!accessor || !accessor->getLoader())
    {
        std::cerr << "Failed to acquire AssimpLoaderInterface from plugin\n";
        return 1;
    }

    Ogre_Assimp::AssimpLoaderOptions options;
    options.params = Ogre_Assimp::AssimpLoaderOptions::LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE;

    {
        auto asset = accessor->getLoader()->loadManagedFromFileSystem(argv[1], options);
        auto instance = asset.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);

        float angle = 0.0f;
        while(!ctx.window->isClosed())
        {
            Ogre::WindowEventUtilities::messagePump();
            if(auto* rootNode = instance.getRootNode())
            {
                angle += 0.01f;
                rootNode->setOrientation(Ogre::Quaternion(Ogre::Radian(angle), Ogre::Vector3::UNIT_Y));
            }
            if(!ctx.root->renderOneFrame())
                break;
        }
    }

    ctx.root->unloadPlugin(OGRE_ASSIMP_PLUGIN_PATH);
    return 0;
}
