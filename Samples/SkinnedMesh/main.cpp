#include "SamplesCommon.h"
#include <Ogre_Assimp.hpp>

#include <Animation/OgreSkeletonAnimation.h>
#include <Animation/OgreSkeletonInstance.h>
#include <OgreTimer.h>

#include <iostream>
#include <vector>

int main(int argc, char** argv)
{
    if(argc < 2)
    {
        std::cout << "Usage: Sample_SkinnedMesh <path-to-animated-model>\n";
        return 0;
    }

    OgreAssimpSamples::OgreSampleContext ctx;
    if(!ctx.init("Ogre_Assimp Sample - SkinnedMesh", false, 1280, 720, "sample_skinned_mesh.log"))
        return 1;

    Ogre_Assimp::AssimpLoader loader;
    Ogre_Assimp::AssimpLoaderOptions options;
    options.params = Ogre_Assimp::AssimpLoaderOptions::LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE;

    auto asset = loader.loadManagedFromFileSystem(argv[1], options);
    auto instance = asset.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);

    std::vector<Ogre::SkeletonAnimation*> activeAnims;
    for(Ogre::Item* item : instance.getItems())
    {
        if(!item)
            continue;
        if(Ogre::SkeletonInstance* skelInst = item->getSkeletonInstance())
        {
            auto& anims = skelInst->getAnimationsNonConst();
            if(!anims.empty())
            {
                anims.front().setEnabled(true);
                anims.front().setLoop(true);
                activeAnims.push_back(&anims.front());
            }
        }
    }

    Ogre::Timer timer;
    unsigned long lastUs = timer.getMicroseconds();

    while(!ctx.window->isClosed())
    {
        Ogre::WindowEventUtilities::messagePump();
        const unsigned long nowUs = timer.getMicroseconds();
        const float dt = static_cast<float>(nowUs - lastUs) * 1e-6f;
        lastUs = nowUs;

        for(Ogre::SkeletonAnimation* anim : activeAnims)
        {
            anim->addTime(dt);
        }

        if(!ctx.root->renderOneFrame())
            break;
    }

    return 0;
}
