#pragma once
#include <string>
#include <cstdint>
#include <array>
#include <vector>
#include <memory>
#include <Eigen/Dense>

#include "WPPuppet.hpp"

namespace wallpaper
{

class WPShaderInfo;

namespace wpscene
{
class WPMaterial;
};
namespace fs
{
class VFS;
};

struct WPMdl {
    i32 mdlv { 13 };
    i32 mdls { 1 };
    i32 mdla { 1 };

    std::string mat_json_file;
    struct Vertex {
        std::array<float, 3>    position;
        std::array<uint32_t, 4> blend_indices;
        std::array<float, 4>    weight;
        std::array<float, 2>    texcoord;
    };
    std::vector<Vertex>                  vertexs;
    std::vector<std::array<uint16_t, 3>> indices;

    // std::vector<Eigen::Matrix<float, 3, 4>> bones;
    std::shared_ptr<WPPuppet> puppet;
    // combo
    // SKINNING = 1
    // BONECOUNT

    // input
    // uvec4 a_BlendIndices
    // vec4 a_BlendWeights
    // uniform mat4x3 g_Bones[BONECOUNT]
};

// Mural: a bone-relative point other models can hang from ("attachment" in scene.json).
struct WPModelAttachment {
    std::string     name;
    u32             bone { 0 };
    Eigen::Affine3f transform { Eigen::Affine3f::Identity() };
};

// Mural: a 3D model (MDLV0026+ "model" objects). Each mesh keeps the file's interleaved
// vertex layout: position, normal, tangent (vec4), [blend indices, blend weights], uv.
struct WPModel {
    struct Mesh {
        std::string           material;
        bool                  skinned { false };
        bool                  uv4 { false }; // uv + lightmap uv (a_TexCoordVec4)
        u32                   stride { 12 }; // floats per vertex
        std::vector<float>    vertices;
        std::vector<uint16_t> indices;
    };
    std::vector<Mesh>              meshes;
    WPMdl                          skeleton; // .puppet is null for static models
    std::vector<WPModelAttachment> attachments;

    bool Skinned() const { return skeleton.puppet && ! skeleton.puppet->bones.empty(); }
};

class SceneMesh;

class WPMdlParser {
public:
    static bool Parse(std::string_view path, fs::VFS&, WPMdl&);
    static bool ParseModel(std::string_view path, fs::VFS&, WPModel&);
    static void GenModelMesh(SceneMesh& mesh, const WPModel& model, usize mesh_index);

    static void AddPuppetShaderInfo(WPShaderInfo& info, const WPMdl& mdl);
    static void AddPuppetMatInfo(wpscene::WPMaterial& mat, const WPMdl& mdl);

    static void GenPuppetMesh(SceneMesh& mesh, const WPMdl& mdl,
                              std::span<const WPPuppetLayer::AnimationLayer> layers = {});
};

} // namespace wallpaper
