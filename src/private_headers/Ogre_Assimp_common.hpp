#pragma once

#include <sstream>
#include <string>

#include <OgreMatrix4.h>
#include <OgreQuaternion.h>
#include <OgreVector3.h>
#include <assimp/matrix4x4.h>

namespace Ogre_Assimp
{
    void OgreLog(const std::string& message);
    void OgreLog(const std::stringstream& message);
    void OgreLogInfo(const std::string& message, bool quiet);
    void OgreLogWarn(const std::string& message);
    void OgreLogError(const std::string& message);

    Ogre::Matrix4 toOgreMatrix4(const aiMatrix4x4& m);

    Ogre::Vector3 componentwiseDivide(const Ogre::Vector3& num, const Ogre::Vector3& den);

    /// Decomposes a transform matrix safely even when one or more scale axes are zero
    /// (e.g. hidden glTF nodes scaled to 0), avoiding NaNs in rotation and scale.
    void safeDecompose(const Ogre::Matrix4& mat,
                       Ogre::Vector3& outPosition,
                       Ogre::Vector3& outScale,
                       Ogre::Quaternion& outOrientation);

    std::string sanitizeName(const std::string& name);
} // namespace Ogre_Assimp
