# Ogre_Assimp

Assimp asset loader plugin and library for **Ogre-Next (4.x)**, modeled after [Ogre_glTF](https://github.com/Ybalrid/Ogre_glTF) and ported from OGRE 1.x's `PlugIns/Assimp` module.

`Ogre_Assimp` imports 40+ 3D asset formats via Open Asset Import Library (Assimp) directly into Ogre-Next `v2::Mesh` VAOs, `HlmsPbsDatablock` materials, `TextureGpu` textures (with optional cross-asset pooling), `v1::Skeleton` + `v2` `SkeletonInstance` animations, and bone-attached `Ogre::TagPoint` subtrees while keeping `<assimp/...>` headers completely hidden behind a pImpl boundary.

## Features

- **Multi-format asset loading via Assimp** (`gltf`, `glb`, `obj`, `fbx`, `dae`, `ply`, `stl`, `3ds`, `x`, and all formats supported by the linked Assimp build).
- **Direct Ogre-Next 4.0 GPU pipeline**:
  - Builds interleaved `BT_IMMUTABLE` `VertexBufferPacked` and `16/32-bit` `IndexBufferPacked` objects wrapped in `Ogre::VertexArrayObject` (`VpNormal` + `VpShadow`).
  - Supports positions, normals (or smooth/flat fallback generation), `VET_FLOAT4` tangents (preserved or generated via Lengyel's method when normal maps are bound), `VET_FLOAT4` vertex colors, up to 8 UV channels, negative-determinant winding flips, and tight AABBs.
  - Falls back cleanly to a cloned `_noNormalMap` datablock if a mesh with a normal-mapped material lacks UVs or tangents.
- **PBR & Classic Material Support (`HlmsPbsDatablock`)**:
  - Metallic-Roughness PBR (`AI_MATKEY_BASE_COLOR`, `aiTextureType_GLTF_METALLIC_ROUGHNESS` extracting G=roughness / B=metallic channels, separate `METALNESS` / `DIFFUSE_ROUGHNESS`).
  - Specular-Glossiness & Classic Phong/Lambert (`SpecularWorkflow`, `SHININESS` conversion and shininess map inversion).
  - Unlit materials (`aiShadingMode_Unlit` / `$mat.gltf.unlit`) represented safely without requiring `HlmsUnlit` registration.
  - Emissive color & intensity, clearcoat factor/roughness, normal map scale weight, two-sided culling, and `OPAQUE` / `MASK` / `BLEND` alpha modes.
- **Texture Decoding & Pooling (`texturePool` / `textureImporter`)**:
  - Loads embedded Assimp textures (`*0`, raw `aiTexel` and compressed images), filesystem relative paths (including `%20`-encoded URIs), and Ogre `ResourceGroupManager` resources (including archives).
  - Handles `Image2` decoding, `PFG_RGBA8_UNORM` fallback conversion, native compressed DDS passthrough, per-channel extraction/inversion, and sampler filter/wrap translation.
  - Managed assets share immutable textures through a content-hashed `texturePool`.
- **Skeletons, Animations & `TagPoint`s**:
  - Pointer-keyed scene graph analysis handles non-bone ancestors above skeletons, duplicate node names, and bone-attached rigid child subtrees (`Ogre::TagPoint` + `createChildTagPoint()`).
  - Properly computes positive delta keyframes relative to bone rest transforms, handles zero-scale keyframes without NaNs, supports `animationSpeedModifier`, `customAnimationName`, and `LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE`.
- **Managed Lifetime & Rollback**:
  - `AssimpLoader::loadManagedFromFileSystem`, `loadManagedFromResource`, and `loadManagedFromMemory` return a `ManagedAsset` producing RAII `SceneInstance` handles and cleanly releasing meshes, skeletons, datablocks, and pooled textures in strict reverse dependency order.
- **Dual Usage Model**:
  - Link against `Ogre_Assimp::Ogre_Assimp` directly, or load as a standard Ogre plugin (`Root::loadPlugin`) and discover via `Ogre_Assimp::assimpPluginAccessor::findPlugin()`.

## Build Requirements

- C++17 compiler (tested with MSVC 2022)
- CMake >= 3.16
- Ogre-Next 4.x (`OgreNextMain`, `OgreNextHlmsPbs`)
- Assimp 5.x (`assimp::assimp`)

## CMake Options

| Option | Default | Description |
| --- | --- | --- |
| `Ogre_Assimp_STATIC` | `OFF` | Build static library instead of shared DLL/plugin |
| `Ogre_Assimp_BUILD_TESTS` | `ON` | Build automated CTest integration suite |
| `Ogre_Assimp_BUILD_SAMPLES` | `OFF` | Build sample applications (`Sample_LoadMesh`, `Sample_SkinnedMesh`) |

### Configure & Build Example (Windows + vcpkg)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:/Users/ohmyg/AppData/Roaming/vcpkg/installed/x64-windows" `
  -DOgre_Assimp_BUILD_TESTS=ON `
  -DOgre_Assimp_BUILD_SAMPLES=ON

cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## Usage Examples

### Managed Asset + SceneInstance (Recommended)

```cpp
#include <Ogre_Assimp.hpp>

Ogre_Assimp::AssimpLoader loader;
Ogre_Assimp::AssimpLoaderOptions opts;
opts.params = Ogre_Assimp::AssimpLoaderOptions::LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE;
opts.animationSpeedModifier = 1.0f;

Ogre_Assimp::ManagedAsset asset = loader.loadManagedFromFileSystem("model.glb", opts);
Ogre_Assimp::SceneInstance instance = asset.instantiate(sceneMgr->getRootSceneNode(), sceneMgr);

// Animate if skeletal
for (Ogre::Item* item : instance.getItems())
{
    if (auto* skel = item->getSkeletonInstance())
    {
        auto& anims = skel->getAnimationsNonConst();
        if (!anims.empty())
        {
            anims.front().setEnabled(true);
            anims.front().setLoop(true);
            anims.front().addTime(deltaSeconds);
        }
    }
}
```

### Runtime Plugin Discovery (Without Directly Linking `Ogre_Assimp`)

```cpp
#include <Ogre_Assimp_OgrePlugin.hpp>

root->loadPlugin("Ogre_Assimp", false, nullptr);
if (auto* accessor = Ogre_Assimp::assimpPluginAccessor::findPlugin())
{
    auto asset = accessor->getLoader()->loadManagedFromResource("CesiumMan.glb", "Assets");
    auto scene = asset.instantiate(sceneMgr->getRootSceneNode(), sceneMgr);
}
```
