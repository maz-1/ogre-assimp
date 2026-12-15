#include "Ogre_Assimp_OgrePlugin.hpp"
#include "Ogre_Assimp_common.hpp"

#include <OgreAbiUtils.h>
#include <OgreRoot.h>

namespace Ogre_Assimp
{
    AssimpLoaderPlugin::AssimpLoaderPlugin() = default;
    AssimpLoaderPlugin::~AssimpLoaderPlugin() = default;

    const Ogre::String& AssimpLoaderPlugin::getName() const
    {
        return name;
    }

    void AssimpLoaderPlugin::install(const Ogre::NameValuePairList* /*options*/)
    {
        OgreLog("Installed Ogre Assimp Loader plugin");
    }

    void AssimpLoaderPlugin::initialise()
    {
        OgreLog("Initializing Ogre Assimp Loader plugin");
        if(!loader)
            loader = std::make_unique<Ogre_Assimp::AssimpLoader>();
    }

    void AssimpLoaderPlugin::shutdown()
    {
        OgreLog("Shutting down Ogre Assimp Loader plugin");
        loader.reset();
    }

    void AssimpLoaderPlugin::uninstall()
    {
        OgreLog("Uninstalled Ogre Assimp Loader plugin");
    }

    void AssimpLoaderPlugin::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }
} // namespace Ogre_Assimp

#ifndef Ogre_Assimp_STATIC

namespace
{
    Ogre_Assimp::AssimpLoaderPlugin* gPluginInstance = nullptr;
}

extern "C" void Ogre_Assimp_EXPORT dllStartPlugin(const Ogre::NameValuePairList* options)
{
    if(gPluginInstance)
    {
        Ogre_Assimp::OgreLogError("dllStartPlugin called multiple times without dllStopPlugin");
        return;
    }

    Ogre_Assimp::OgreLog("Starting Ogre_Assimp plugin");
    gPluginInstance = new Ogre_Assimp::AssimpLoaderPlugin;
    Ogre::Root::getSingleton().installPlugin(gPluginInstance, options);
}

extern "C" void Ogre_Assimp_EXPORT dllStopPlugin(void)
{
    if(!gPluginInstance)
        return;

    Ogre_Assimp::OgreLog("Stopping Ogre_Assimp plugin");
    Ogre::Root::getSingleton().uninstallPlugin(gPluginInstance);
    delete gPluginInstance;
    gPluginInstance = nullptr;
}

#endif
