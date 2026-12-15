#pragma once

#include "Ogre_Assimp_DLL.hpp"
#include "Ogre_Assimp.hpp"

#include <OgrePlugin.h>

#include <algorithm>
#include <iterator>
#include <memory>

namespace Ogre_Assimp
{
    /// Interface callable from plugin users without directly linking Ogre_Assimp.
    struct assimpPluginAccessor
    {
        virtual ~assimpPluginAccessor() = default;

        /// Return an AssimpLoaderInterface instance managed by the plugin.
        virtual AssimpLoaderInterface* getLoader() const = 0;

        /// Search installed Ogre plugins for "Ogre Assimp Loader" and cast to assimpPluginAccessor.
        static assimpPluginAccessor* findPlugin()
        {
            const auto& list = Ogre::Root::getSingleton().getInstalledPlugins();
            const auto it = std::find_if(std::begin(list), std::end(list), [](const Ogre::Plugin* plugPtr) {
                static const Ogre::String pluginName = "Ogre Assimp Loader";
                return plugPtr && plugPtr->getName() == pluginName;
            });

            if(it != std::end(list))
                return dynamic_cast<assimpPluginAccessor*>(*it);

            return nullptr;
        }
    };

    /// Ogre::Plugin implementation that also implements assimpPluginAccessor.
    class Ogre_Assimp_EXPORT AssimpLoaderPlugin final : public Ogre::Plugin, public assimpPluginAccessor
    {
        Ogre::String name = "Ogre Assimp Loader";
        std::unique_ptr<Ogre_Assimp::AssimpLoader> loader;

    public:
        AssimpLoaderPlugin();
        ~AssimpLoaderPlugin() override;

        const Ogre::String& getName() const override;
        void install(const Ogre::NameValuePairList* options) override;
        void initialise() override;
        void shutdown() override;
        void uninstall() override;
        void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        AssimpLoaderInterface* getLoader() const override
        {
            return loader.get();
        }
    };
} // namespace Ogre_Assimp
