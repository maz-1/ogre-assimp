#pragma once

#include <Compositor/OgreCompositorManager2.h>
#include <Compositor/OgreCompositorWorkspace.h>
#include <OgreAbiUtils.h>
#include <OgreArchiveManager.h>
#include <OgreCamera.h>
#include <OgreConfigFile.h>
#include <OgreHlmsManager.h>
#include <OgreHlmsPbs.h>
#include <OgreLight.h>
#include <OgreLogManager.h>
#include <OgreResourceGroupManager.h>
#include <OgreRoot.h>
#include <OgreSceneManager.h>
#include <OgreWindow.h>
#include <OgreWindowEventUtilities.h>

#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace OgreAssimpSamples
{
    inline std::string joinPath(const std::string& a, const std::string& b)
    {
        if(a.empty())
            return b;
        if(a.back() == '/' || a.back() == '\\')
            return a + b;
        return a + "/" + b;
    }

    struct OgreSampleContext
    {
        std::unique_ptr<Ogre::Root> root;
        Ogre::Window* window = nullptr;
        Ogre::SceneManager* sceneMgr = nullptr;
        Ogre::Camera* camera = nullptr;
        Ogre::CompositorWorkspace* workspace = nullptr;

        ~OgreSampleContext()
        {
            shutdown();
        }

        bool init(const std::string& windowTitle,
                  bool hidden = false,
                  unsigned int width = 1280,
                  unsigned int height = 720,
                  const std::string& logFile = "ogre_assimp.log")
        {
            const Ogre::AbiCookie abiCookie = Ogre::generateAbiCookie();
            root = std::make_unique<Ogre::Root>(&abiCookie, "", "", logFile);

#ifdef _DEBUG
            const char* debugSuffix = "_d";
#else
            const char* debugSuffix = "";
#endif

            const std::vector<std::string> candidates = {
                std::string("RenderSystem_Direct3D11") + debugSuffix,
                std::string("RenderSystem_GL3Plus") + debugSuffix,
                "RenderSystem_Direct3D11",
                "RenderSystem_GL3Plus"
            };

            const std::string pluginDir = OGRE_RENDERSYSTEM_DIR;
            for(const auto& pluginName : candidates)
            {
                try
                {
                    const std::string fullPath = pluginDir.empty()
                                                     ? pluginName
                                                     : joinPath(pluginDir, pluginName);
                    root->loadPlugin(fullPath, false, nullptr);
                    if(!root->getAvailableRenderers().empty())
                        break;
                }
                catch(const Ogre::Exception&)
                {
                }
            }

            const auto& renderers = root->getAvailableRenderers();
            if(renderers.empty())
            {
                std::cerr << "No Ogre RenderSystem could be loaded from: " << pluginDir << '\n';
                return false;
            }

            Ogre::RenderSystem* selectedRs = renderers.front();
            root->setRenderSystem(selectedRs);
            root->initialise(false);

            Ogre::NameValuePairList winParams;
            winParams["vsync"] = "false";
            if(hidden)
                winParams["hidden"] = "true";

            window = root->createRenderWindow(windowTitle, width, height, false, &winParams);
            if(!window)
            {
                std::cerr << "Failed to create Ogre::Window\n";
                return false;
            }

            registerHlmsPbs(OGRE_NEXT_MEDIA_DIR);
            Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups(true);

            sceneMgr = root->createSceneManager(Ogre::ST_GENERIC, 1, "MainSceneManager");
            camera = sceneMgr->createCamera("MainCamera");
            camera->setPosition(Ogre::Vector3(0.0f, 1.0f, 5.0f));
            camera->lookAt(Ogre::Vector3::ZERO);
            camera->setNearClipDistance(0.05f);
            camera->setFarClipDistance(1000.0f);
            camera->setAutoAspectRatio(true);

            Ogre::Light* keyLight = sceneMgr->createLight();
            Ogre::SceneNode* lightNode = sceneMgr->getRootSceneNode()->createChildSceneNode();
            lightNode->attachObject(keyLight);
            keyLight->setType(Ogre::Light::LT_DIRECTIONAL);
            keyLight->setDirection(Ogre::Vector3(-0.6f, -1.0f, -0.5f).normalisedCopy());
            keyLight->setPowerScale(3.14159f);
            sceneMgr->setAmbientLight(
                Ogre::ColourValue(0.35f, 0.35f, 0.4f),
                Ogre::ColourValue(0.15f, 0.15f, 0.2f),
                Ogre::Vector3::UNIT_Y);

            auto* compositor = root->getCompositorManager2();
            const char workspaceDef[] = "BasicSampleWorkspace";
            if(!compositor->hasWorkspaceDefinition(workspaceDef))
            {
                compositor->createBasicWorkspaceDef(workspaceDef, Ogre::ColourValue(0.15f, 0.18f, 0.22f));
            }
            workspace = compositor->addWorkspace(sceneMgr, window->getTexture(), camera, workspaceDef, true);
            return workspace != nullptr;
        }

        void shutdown()
        {
            if(root)
            {
                root.reset();
            }
            window = nullptr;
            sceneMgr = nullptr;
            camera = nullptr;
            workspace = nullptr;
        }

    private:
        void registerHlmsPbs(const std::string& mediaRoot)
        {
            if(mediaRoot.empty())
                return;

            Ogre::String mainFolderPath;
            Ogre::StringVector libraryFoldersPaths;
            Ogre::HlmsPbs::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

            const std::string rootHlms = joinPath(mediaRoot, "");
            Ogre::Archive* archivePbs = Ogre::ArchiveManager::getSingletonPtr()->load(
                rootHlms + mainFolderPath, "FileSystem", true);

            Ogre::ArchiveVec archiveLibraryFolders;
            for(const auto& libPath : libraryFoldersPaths)
            {
                Ogre::Archive* arch = Ogre::ArchiveManager::getSingletonPtr()->load(
                    rootHlms + libPath, "FileSystem", true);
                archiveLibraryFolders.push_back(arch);
            }

            Ogre::HlmsPbs* hlmsPbs = OGRE_NEW Ogre::HlmsPbs(archivePbs, &archiveLibraryFolders);
            Ogre::Root::getSingleton().getHlmsManager()->registerHlms(hlmsPbs);

            // Common material / texture locations used by PBS helper passes when present
            Ogre::ResourceGroupManager::getSingleton().addResourceLocation(
                joinPath(mediaRoot, "2.0/scripts/materials/Common"), "FileSystem", "General");
            Ogre::ResourceGroupManager::getSingleton().addResourceLocation(
                joinPath(mediaRoot, "materials/textures"), "FileSystem", "General");
        }
    };
} // namespace OgreAssimpSamples
