#include "Ogre_Assimp_common.hpp"

#include <OgreLogManager.h>

#include <algorithm>
#include <cmath>

namespace Ogre_Assimp
{
    void OgreLog(const std::string& message)
    {
#ifdef _DEBUG
        if(auto* logMgr = Ogre::LogManager::getSingletonPtr())
            logMgr->logMessage("Ogre_Assimp: " + message);
#else
        (void)message;
#endif
    }

    void OgreLog(const std::stringstream& message)
    {
#ifdef _DEBUG
        OgreLog(message.str());
#else
        (void)message;
#endif
    }

    void OgreLogInfo(const std::string& message, bool quiet)
    {
        if(quiet)
            return;
        if(auto* logMgr = Ogre::LogManager::getSingletonPtr())
            logMgr->logMessage("Ogre_Assimp: " + message, Ogre::LML_NORMAL);
    }

    void OgreLogWarn(const std::string& message)
    {
        if(auto* logMgr = Ogre::LogManager::getSingletonPtr())
            logMgr->logMessage("Ogre_Assimp [WARN]: " + message, Ogre::LML_NORMAL);
    }

    void OgreLogError(const std::string& message)
    {
        if(auto* logMgr = Ogre::LogManager::getSingletonPtr())
            logMgr->logMessage("Ogre_Assimp [ERROR]: " + message, Ogre::LML_CRITICAL);
    }

    Ogre::Matrix4 toOgreMatrix4(const aiMatrix4x4& m)
    {
        return Ogre::Matrix4(
            static_cast<Ogre::Real>(m.a1), static_cast<Ogre::Real>(m.a2), static_cast<Ogre::Real>(m.a3), static_cast<Ogre::Real>(m.a4),
            static_cast<Ogre::Real>(m.b1), static_cast<Ogre::Real>(m.b2), static_cast<Ogre::Real>(m.b3), static_cast<Ogre::Real>(m.b4),
            static_cast<Ogre::Real>(m.c1), static_cast<Ogre::Real>(m.c2), static_cast<Ogre::Real>(m.c3), static_cast<Ogre::Real>(m.c4),
            static_cast<Ogre::Real>(m.d1), static_cast<Ogre::Real>(m.d2), static_cast<Ogre::Real>(m.d3), static_cast<Ogre::Real>(m.d4));
    }

    Ogre::Vector3 componentwiseDivide(const Ogre::Vector3& num, const Ogre::Vector3& den)
    {
        return Ogre::Vector3(
            den.x != 0 ? num.x / den.x : num.x,
            den.y != 0 ? num.y / den.y : num.y,
            den.z != 0 ? num.z / den.z : num.z);
    }

    void safeDecompose(const Ogre::Matrix4& mat,
                       Ogre::Vector3& outPosition,
                       Ogre::Vector3& outScale,
                       Ogre::Quaternion& outOrientation)
    {
        outPosition = mat.getTrans();
        if(!std::isfinite(outPosition.x) || !std::isfinite(outPosition.y) || !std::isfinite(outPosition.z))
            outPosition = Ogre::Vector3::ZERO;

        Ogre::Vector3 cols[3] = {
            Ogre::Vector3(mat[0][0], mat[1][0], mat[2][0]),
            Ogre::Vector3(mat[0][1], mat[1][1], mat[2][1]),
            Ogre::Vector3(mat[0][2], mat[1][2], mat[2][2])
        };

        const Ogre::Real eps = static_cast<Ogre::Real>(1e-8);
        const Ogre::Real lens[3] = { cols[0].length(), cols[1].length(), cols[2].length() };
        const bool zero[3] = { lens[0] <= eps, lens[1] <= eps, lens[2] <= eps };

        if(!zero[0] && !zero[1] && !zero[2])
        {
            Ogre::Vector3 pos;
            mat.decomposition(pos, outScale, outOrientation);
            outOrientation.normalise();
            if(!std::isfinite(outOrientation.w) || !std::isfinite(outOrientation.x) ||
               !std::isfinite(outOrientation.y) || !std::isfinite(outOrientation.z))
                outOrientation = Ogre::Quaternion::IDENTITY;
            return;
        }

        const int zeroCount = (zero[0] ? 1 : 0) + (zero[1] ? 1 : 0) + (zero[2] ? 1 : 0);
        if(zeroCount == 3)
        {
            outScale = Ogre::Vector3::ZERO;
            outOrientation = Ogre::Quaternion::IDENTITY;
            return;
        }

        Ogre::Matrix4 nonSingular = mat;
        if(zeroCount == 1)
        {
            const int zi = zero[0] ? 0 : (zero[1] ? 1 : 2);
            const int i1 = (zi + 1) % 3;
            const int i2 = (zi + 2) % 3;
            Ogre::Vector3 ortho = cols[i1].crossProduct(cols[i2]);
            if(ortho.squaredLength() <= eps * eps)
            {
                Ogre::Vector3 ref = std::abs(cols[i1].normalisedCopy().x) < 0.9f
                    ? Ogre::Vector3::UNIT_X
                    : Ogre::Vector3::UNIT_Y;
                ortho = cols[i1].crossProduct(ref);
            }
            ortho.normalise();
            nonSingular[0][zi] = ortho.x;
            nonSingular[1][zi] = ortho.y;
            nonSingular[2][zi] = ortho.z;
        }
        else // zeroCount == 2
        {
            const int vi = !zero[0] ? 0 : (!zero[1] ? 1 : 2);
            const int i1 = (vi + 1) % 3;
            const int i2 = (vi + 2) % 3;
            Ogre::Vector3 v0 = cols[vi].normalisedCopy();
            Ogre::Vector3 ref = std::abs(v0.x) < 0.9f ? Ogre::Vector3::UNIT_X : Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 v1 = v0.crossProduct(ref).normalisedCopy();
            Ogre::Vector3 v2 = v0.crossProduct(v1).normalisedCopy();
            nonSingular[0][i1] = v1.x;
            nonSingular[1][i1] = v1.y;
            nonSingular[2][i1] = v1.z;
            nonSingular[0][i2] = v2.x;
            nonSingular[1][i2] = v2.y;
            nonSingular[2][i2] = v2.z;
        }

        Ogre::Vector3 pos;
        nonSingular.decomposition(pos, outScale, outOrientation);
        outOrientation.normalise();
        if(!std::isfinite(outOrientation.w) || !std::isfinite(outOrientation.x) ||
           !std::isfinite(outOrientation.y) || !std::isfinite(outOrientation.z))
            outOrientation = Ogre::Quaternion::IDENTITY;

        if(zero[0]) outScale.x = 0;
        if(zero[1]) outScale.y = 0;
        if(zero[2]) outScale.z = 0;
    }

    std::string sanitizeName(const std::string& name)
    {
        std::string res = name;
        std::replace(res.begin(), res.end(), ' ', '_');
        return res;
    }
} // namespace Ogre_Assimp
