#pragma once

#include "Mesh.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace rt
{
using UV = std::array<float, 2>;
using RGBA = std::array<float, 4>;
using Transform = std::array<float, 12>;
constexpr unsigned kNone = UINT32_MAX;

struct Surface
{
    unsigned firstVertex{}, material = kNone;
    std::vector<Vec3> normals;
    std::vector<RGBA> tangents;
    std::vector<UV> uvs;
};

struct Object
{
    uint64_t id{};
    unsigned mesh{};
    Transform world{};
    std::map<unsigned, unsigned> overrides;
};

struct Binding
{
    unsigned image = kNone, wrapS{}, wrapT{}, mag{}, minFilter{};
};

struct Material
{
    RGBA baseColor{1, 1, 1, 1};
    float metallic{}, roughness{};
    Vec3 emissive{};
    float normalScale{}, occlusionStrength{}, alphaCutoff{};
    unsigned alphaMode{}, doubleSided{};
    // Base color, metallic-roughness, emissive, normal, occlusion.
    std::array<Binding, 5> textures;
    bool Textured() const;
};

struct Texture
{
    unsigned width{}, height{}, bits{};
    std::vector<unsigned char> pixels;
};

struct Camera
{
    uint64_t id{};
    Transform world{};
    bool orthographic{};
    float x{}, y{}, nearClip{}, farClip{}; // yfov/aspect or xmag/ymag; 0 = unspecified.
};

struct SceneNode
{
    uint64_t id{}, parent{}; // A parent of 0 marks a root.
    std::string name;
};

// CPU-only transport. Mesh-local triangle.materialSlot indexes surfaces[mesh].
struct ScenePacket
{
    std::vector<Mesh> meshes;
    std::vector<std::vector<Surface>> surfaces;
    std::vector<Object> objects;
    std::vector<Material> materials;
    std::vector<Texture> images;
    std::vector<Camera> cameras;
    std::vector<SceneNode> nodes; // Editor hierarchy only; empty for v1.

    unsigned MaterialIndex(const Object& object, unsigned slot) const;
};

[[nodiscard]] ScenePacket LoadScene(const std::filesystem::path& file);
}
