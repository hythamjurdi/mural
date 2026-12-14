#include "WPSceneParser.hpp"
#include "WPJson.hpp"
#include "WPSceneText.hpp"
#include "WPSceneScriptHost.hpp"
#include <unordered_set>
#include <deque>
#include <map>
#include <set>
#include <functional>
#include <regex>
#include "WPUserProperties.hpp"

#include "Utils/String.h"
#include "Utils/Logging.h"
#include "Utils/Algorism.h"
#include "Core/Visitors.hpp"
#include "Core/StringHelper.hpp"
#include "Core/ArrayHelper.hpp"
#include "SpecTexs.hpp"

#include "WPShaderParser.hpp"
#include "WPSceneScript.hpp"
#include "WPTexImageParser.hpp"
#include "WPParticleParser.hpp"
#include "WPSoundParser.hpp"
#include "WPMdlParser.hpp"

#include "Particle/WPParticleRawGener.h"
#include "Particle/ParticleSystem.h"

#include "WPShaderValueUpdater.hpp"
#include "wpscene/WPImageObject.h"
#include "wpscene/WPParticleObject.h"
#include "wpscene/WPSoundObject.h"
#include "wpscene/WPLightObject.hpp"
#include "wpscene/WPModelObject.h"
#include "WPScene3D.hpp"
#include "wpscene/WPScene.h"

#include "Fs/VFS.h"
#include "OrthoCamera.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <random>
#include <cmath>
#include <functional>
#include <regex>
#include <variant>
#include <Eigen/Dense>

using namespace wallpaper;
using namespace Eigen;

std::string getAddr(void* p) { return std::to_string(reinterpret_cast<intptr_t>(p)); }

struct ParseContext {
    std::shared_ptr<Scene> scene;
    WPShaderValueUpdater*  shader_updater;
    i32                    ortho_w;
    i32                    ortho_h;
    fs::VFS*               vfs;

    ShaderValueMap               global_base_uniforms;
    std::shared_ptr<SceneNode>   effect_camera_node;
    std::shared_ptr<SceneNode>   global_camera_node;
    std::shared_ptr<SceneNode>   global_perspective_camera_node;
    std::shared_ptr<SceneShader> text_shader;
    // Mural: ids of layers other layers sample via _rt_imageLayerComposite_<id>_a
    std::unordered_set<i32> link_targets;
    // Mural: the scene runs scripts (which may show layers that start hidden)
    bool has_scripts { false };
    bool shadows { false };     // Mural: a directional light casts shadows (3D scenes)
    // Mural: planar reflections: 3D meshes drawn again mirrored, for materials that sample
    // _rt_Reflection
    struct ReflectMesh {
        std::shared_ptr<SceneNode>     node;
        std::shared_ptr<SceneMesh>     mesh;
        std::shared_ptr<SceneMaterial> material;
        WPShaderValueData              data;
        SceneNode::DepthState          depth;
        WPScene3D::ModelInstance*      instance { nullptr };
        bool                           reflector { false };
        double                         mean_y { 0 };
    };
    std::vector<ReflectMesh> reflect_meshes;
    i32  shadow_light_id { 0 };          // the sun
    std::vector<i32> shadow_point_ids;   // point/spot lights (up to 2)
    std::array<double, 3> shadow_cascades { 3, 12, 40 };
    const nlohmann::json* scene_json { nullptr };
    // Mural: shader constants driven by scene scripts, registered once the layers are known
    struct UniformScript {
        SceneNode*     node;
        i32            object_id;
        std::string    uniform;
        nlohmann::json property;
    };
    std::vector<UniformScript> uniform_scripts;
    // Mural: 3D scenes (perspective camera, models)
    bool                                                      is3d { false };
    std::unordered_map<std::string, std::shared_ptr<WPModel>> models;
    std::unordered_map<i32, WPScene3D::ModelInstance*>        model_instances;
    std::map<std::pair<const void*, int>, std::shared_ptr<SceneMesh>> model_meshes;
};

using WPObjectVar = std::variant<std::monostate, wpscene::WPImageObject, wpscene::WPParticleObject,
                                 wpscene::WPSoundObject, wpscene::WPLightObject,
                                 wpscene::WPModelObject>;

namespace
{
struct SceneObject {
    enum class TransformState
    {
        Unresolved,
        Resolving,
        Resolved
    };

    explicit SceneObject(const nlohmann::json& json): json(json) {}

    const nlohmann::json&      json;
    i32                        id { 0 };
    i32                        parent_id { 0 };
    WPObjectVar                payload;
    std::shared_ptr<SceneNode> node;
    SceneObject*               parent { nullptr };
    TransformState             state { TransformState::Unresolved };
};

// mapRate < 1.0
void GenCardMesh(SceneMesh& mesh, const std::array<uint16_t, 2> size,
                 const std::array<float, 2> mapRate = { 1.0f, 1.0f }) {
    float left   = -(size[0] / 2.0f);
    float right  = size[0] / 2.0f;
    float bottom = -(size[1] / 2.0f);
    float top    = size[1] / 2.0f;
    float z      = 0.0f;

    float tw = mapRate[0], th = mapRate[1];

    // clang-format off
	const std::array pos = {
		left, bottom, z,
		left,  top, z,
		right, bottom, z,
		right,  top, z,
	};
	const std::array texCoord = {
		0.0f, th,
		0.0f, 0.0f,
		tw, th,
		tw, 0.0f,
	};
    // clang-format on

    SceneVertexArray vertex(
        {
            { WE_IN_POSITION.data(), VertexType::FLOAT3 },
            { WE_IN_TEXCOORD.data(), VertexType::FLOAT2 },
        },
        4);
    vertex.SetVertex(WE_IN_POSITION, pos);
    vertex.SetVertex(WE_IN_TEXCOORD, texCoord);
    mesh.AddVertexArray(std::move(vertex));
}

void SetParticleMesh(SceneMesh& mesh, const wpscene::Particle& particle, uint32_t count,
                     bool thick_format) {
    (void)particle;
    std::vector<SceneVertexArray::SceneVertexAttribute> attrs {
        { WE_IN_POSITION.data(), VertexType::FLOAT3 },
        { WE_IN_TEXCOORDVEC4.data(), VertexType::FLOAT4 },
        { WE_IN_COLOR.data(), VertexType::FLOAT4 },
    };
    if (thick_format) {
        attrs.push_back({ WE_IN_TEXCOORDVEC4C1.data(), VertexType::FLOAT4 });
    }
    attrs.push_back({ WE_IN_TEXCOORDC2.data(), VertexType::FLOAT2 });
    mesh.AddVertexArray(SceneVertexArray(attrs, count * 4));
    mesh.AddIndexArray(SceneIndexArray(count));
    mesh.GetVertexArray(0).SetOption(WE_CB_THICK_FORMAT, thick_format);
}

void SetRopeParticleMesh(SceneMesh& mesh, const wpscene::Particle& particle, uint32_t count,
                         bool thick_format) {
    (void)particle;
    std::vector<SceneVertexArray::SceneVertexAttribute> attrs {
        { WE_IN_POSITIONVEC4.data(), VertexType::FLOAT4 },
        { WE_IN_TEXCOORDVEC4.data(), VertexType::FLOAT4 },
        { WE_IN_TEXCOORDVEC4C1.data(), VertexType::FLOAT4 },
    };
    if (thick_format) {
        attrs.push_back({ WE_IN_TEXCOORDVEC4C2.data(), VertexType::FLOAT4 });
        attrs.push_back({ WE_IN_TEXCOORDVEC4C3.data(), VertexType::FLOAT4 });
        attrs.push_back({ WE_IN_TEXCOORDC4.data(), VertexType::FLOAT4 });
    } else {
        attrs.push_back({ WE_IN_TEXCOORDVEC3C2.data(), VertexType::FLOAT4 });
        attrs.push_back({ WE_IN_TEXCOORDC3.data(), VertexType::FLOAT4 });
    }
    attrs.push_back({ WE_IN_COLOR.data(), VertexType::FLOAT4 });
    mesh.AddVertexArray(SceneVertexArray(attrs, count * 4));
    mesh.AddIndexArray(SceneIndexArray(count));
    mesh.GetVertexArray(0).SetOption(WE_PRENDER_ROPE, true);
    mesh.GetVertexArray(0).SetOption(WE_CB_THICK_FORMAT, thick_format);
}

ParticleAnimationMode ToAnimMode(const std::string& str) {
    if (str == "randomframe")
        return ParticleAnimationMode::RANDOMONE;
    else if (str == "sequence")
        return ParticleAnimationMode::SEQUENCE;
    else {
        return ParticleAnimationMode::SEQUENCE;
    }
}

// Mural: an instance can move its control points ("controlpointN" in instanceoverride), and a
// world-space point is a position on the canvas, so it is turned into the emitter's own space
// (e.g. discharges aimed at a point along a character's blade).
bool LoadControlPoint(ParticleSubSystem& pSys, const wpscene::Particle& wp,
                      const wpscene::ParticleInstanceoverride& over,
                      const Eigen::Vector3d&                   objOrigin,
                      const Eigen::Vector3d&                   objScale) {
    std::span<ParticleControlpoint> pcs            = pSys.Controlpoints();
    usize                           s              = std::min(pcs.size(), wp.controlpoints.size());
    bool                            any_link_mouse = false;
    for (usize i = 0; i < pcs.size(); i++) {
        if (i >= s && ! (i < 8 && over.overCp[i])) continue;
        Eigen::Vector3d off = i < s ? Eigen::Vector3d { array_cast<double>(wp.controlpoints[i].offset).data() }
                                    : Eigen::Vector3d::Zero();
        if (i < 8 && over.overCp[i]) off = Eigen::Vector3d { array_cast<double>(over.cp[i]).data() };
        bool world = i < s && wp.controlpoints[i].flags[wpscene::ParticleControlpoint::FlagEnum::worldspace];
        if (world) {
            off -= objOrigin;
            for (int k = 0; k < 3; k++)
                if (std::abs(objScale[k]) > 1e-6) off[k] /= objScale[k];
        }
        pcs[i].offset = off;
        if (i >= s) continue;
        pcs[i].link_mouse =
            wp.controlpoints[i].flags[wpscene::ParticleControlpoint::FlagEnum::link_mouse];
        pcs[i].worldspace =
            wp.controlpoints[i].flags[wpscene::ParticleControlpoint::FlagEnum::worldspace];
        any_link_mouse = any_link_mouse || pcs[i].link_mouse;
    }
    return any_link_mouse;
}
void LoadInitializer(ParticleSubSystem& pSys, const wpscene::Particle& wp,
                     const wpscene::ParticleInstanceoverride& over) {
    for (const auto& ini : wp.initializers) {
        if (ini.contains("name") && ini.at("name") == "mapsequencebetweencontrolpoints") {
            pSys.AddInitializer(WPParticleParser::genMapSequenceInitOp(ini, pSys.Controlpoints()));
            continue;
        }
        pSys.AddInitializer(WPParticleParser::genParticleInitOp(ini));
    }
    if (over.enabled) pSys.AddInitializer(WPParticleParser::genOverrideInitOp(over));
}
void LoadOperator(ParticleSubSystem& pSys, const wpscene::Particle& wp,
                  const wpscene::ParticleInstanceoverride& over) {
    for (const auto& op : wp.operators) {
        pSys.AddOperator(WPParticleParser::genParticleOperatorOp(op, over));
    }
}
void LoadEmitter(ParticleSubSystem& pSys, const wpscene::Particle& wp, float count,
                 bool render_rope) {
    bool sort = render_rope;
    for (const auto& em : wp.emitters) {
        auto newEm = em;
        newEm.rate *= count;
        // newEm.origin[2] -= perspectiveZ;
        pSys.AddEmitter(WPParticleParser::genParticleEmittOp(newEm, sort));
    }
}

ParticleSubSystem::SpawnType ParseSpawnType(std::string_view str) {
    using ST = ParticleSubSystem::SpawnType;
    ST type { ST::STATIC };
    if (str == "eventfollow") {
        type = ST::EVENT_FOLLOW;
    } else if (str == "eventspawn") {
        type = ST::EVENT_SPAWN;
    } else if (str == "eventdeath") {
        type = ST::EVENT_DEATH;
    }
    return type;
};

BlendMode ParseBlendMode(std::string_view str) {
    BlendMode bm;
    if (str == "translucent") {
        bm = BlendMode::Translucent;
    } else if (str == "additive") {
        bm = BlendMode::Additive;
    } else if (str == "normal") {
        bm = BlendMode::Normal;
    } else if (str == "disabled") {
        // seems disabled is normal
        bm = BlendMode::Normal;
    } else if (str == "alphatocoverage") {
        // Mural: alpha-tested cut-outs (foliage); the shader discards (NATIVEBLENDPREP 2)
        bm = BlendMode::Normal;
    } else {
        bm = BlendMode::Normal;
        LOG_ERROR("unknown blending: %s", str.data());
    }
    return bm;
}

// Mural: the scene being parsed draws the camera's depth (3D scenes with particles)
static thread_local bool g_mural_scene_depth = false;

void ParseSpecTexName(std::string& name, const wpscene::WPMaterial& wpmat,
                      const WPShaderInfo& sinfo) {
    if (IsSpecTex(name)) {
        if (name == "_rt_FullFrameBuffer") {
            name = SpecTex_Default;
            if (wpmat.shader == "genericimage2" && ! exists(sinfo.combos, "BLENDMODE")) name = "";
            /*
            if(wpmat.shader == "genericparticle") {
                name = "_rt_ParticleRefract";
            }
            */
        } else if (sstart_with(name, WE_IMAGE_LAYER_COMPOSITE_PREFIX)) {
            LOG_INFO("link tex \"%s\"", name.c_str());
            int         wpid { -1 };
            std::regex  reImgId { R"(_rt_imageLayerComposite_([0-9]+))" };
            std::smatch match;
            if (std::regex_search(name, match, reImgId)) {
                STRTONUM(std::string(match[1]), wpid);
            }
            name = GenLinkTex((u32)wpid);
        } else if (sstart_with(name, WE_MIP_MAPPED_FRAME_BUFFER)) {
        } else if (sstart_with(name, WE_EFFECT_PPONG_PREFIX)) {
        } else if (sstart_with(name, WE_HALF_COMPO_BUFFER_PREFIX)) {
        } else if (sstart_with(name, WE_QUARTER_COMPO_BUFFER_PREFIX)) {
        } else if (sstart_with(name, WE_FULL_COMPO_BUFFER_PREFIX)) {
        } else if (sstart_with(name, WE_OFFSCREEN_RT_PREFIX)) {
        } else if (name == "_rt_FullDepthBuffer") {
            // Mural: 3D scenes keep the camera's depth in a tile of the shadow atlas (soft
            // particles read it there); elsewhere particles keep hard edges
            if (g_mural_scene_depth) name = WE_SHADOW_ATLAS;
            else name.clear();
        } else if (name == SpecTex_Default || sstart_with(name, "_rt_MuralBloom") ||
                   name == "_rt_Reflection") {
        } else if (name == WE_SHADOW_ATLAS) {
        } else if (sstart_with(name, WE_BUFFER_PREFIX)) {
        } else {
            LOG_ERROR("unknown tex \"%s\"", name.c_str());
        }
    }
}

// Mural: draws a model's depth from the shadow-casting light, packed into RGB (stored as
// 1 - depth so the cleared map reads as "far")
constexpr std::string_view kMuralShadowVert = R"(
// [COMBO] {"combo":"SKINNING"}
// [COMBO] {"combo":"BONECOUNT"}
// [COMBO] {"combo":"NATIVEBLENDPREP"}
#include "base/model_vertex_v1.h"
uniform mat4 g_MuralShadowViews[16];
uniform vec4 g_MuralShadowRects[16];
uniform vec4 g_MuralShadowParams[16];
attribute vec3 a_Position;
#if NATIVEBLENDPREP == 2
attribute vec2 a_TexCoord;
varying vec2 v_TexCoord;
#endif
varying float v_Depth;
varying vec3 v_TileClip;
void main() {
#if NATIVEBLENDPREP == 2
	v_TexCoord = a_TexCoord;
#endif
	vec4 worldPos;
#if SKINNING
	ApplySkinningPosition(a_Position, a_BlendIndices, a_BlendWeights, worldPos);
#else
	ApplyPosition(a_Position, worldPos);
#endif
	int view = gl_InstanceIndex;
	vec4 p = mul(worldPos, g_MuralShadowViews[view]);
	vec4 params = g_MuralShadowParams[view];
	v_Depth = params.x > 0.5 ? p.w / max(params.y, 0.001) : p.z / p.w;
	v_TileClip = vec3(p.x, p.y, p.w);
	// into this view's tile of the atlas
	vec4 r = g_MuralShadowRects[view];
	gl_Position = vec4(p.x * (r.z - r.x) + (r.x + r.z - 1.0) * p.w,
	                   p.y * (r.w - r.y) + (1.0 - r.y - r.w) * p.w, p.z, p.w);
}
)";
constexpr std::string_view kMuralShadowFrag = R"(
#if NATIVEBLENDPREP == 2
uniform sampler2D g_Texture0; // {"material":"albedo"}
varying vec2 v_TexCoord;
#endif
varying float v_Depth;
varying vec3 v_TileClip;
void main() {
	if (abs(v_TileClip.x) > v_TileClip.z || abs(v_TileClip.y) > v_TileClip.z) discard;
#if NATIVEBLENDPREP == 2
	if (texSample2D(g_Texture0, v_TexCoord).a < 0.5) discard;
#endif
	float e = 1.0 - clamp(v_Depth, 0.0, 1.0);
	vec3 enc = fract(e * vec3(1.0, 255.0, 65025.0));
	enc -= enc.yzz * vec3(1.0 / 255.0, 1.0 / 255.0, 0.0);
	gl_FragColor = vec4(enc, 1.0);
}
)";

bool LoadMaterial(fs::VFS& vfs, const wpscene::WPMaterial& wpmat, Scene* pScene, SceneNode* pNode,
                  SceneMaterial* pMaterial, WPShaderValueData* pSvData,
                  WPShaderInfo* pWPShaderInfo = nullptr) {
    (void)pNode;

    auto& svData   = *pSvData;
    auto& material = *pMaterial;

    std::unique_ptr<WPShaderInfo> upWPShaderInfo(nullptr);
    if (pWPShaderInfo == nullptr) {
        upWPShaderInfo = std::make_unique<WPShaderInfo>();
        pWPShaderInfo  = upWPShaderInfo.get();
    }

    SceneMaterialCustomShader materialShader;

    auto& shader = materialShader.shader;
    shader       = std::make_shared<SceneShader>();
    shader->name = wpmat.shader;

    std::string shaderPath("/assets/shaders/" + wpmat.shader);
    const bool  builtin = wpmat.shader == "mural_shadowcaster";
    if (g_mural_scene_depth && wpmat.shader.find("particle") != std::string::npos)
        pWPShaderInfo->combos["MURAL_SCENE_DEPTH"] = "1";

    std::array sd_units { WPShaderUnit {
                              .stage           = ShaderType::VERTEX,
                              .src             = builtin ? std::string(kMuralShadowVert)
                                                         : fs::GetFileContent(vfs, shaderPath + ".vert"),
                              .preprocess_info = {},
                          },
                          WPShaderUnit {
                              .stage           = ShaderType::FRAGMENT,
                              .src             = builtin ? std::string(kMuralShadowFrag)
                                                         : fs::GetFileContent(vfs, shaderPath + ".frag"),
                              .preprocess_info = {},
                          } };

    // Mural: Wallpaper Engine (HLSL) can't build a shader that defines its own matrix mul()
    // (the "Color grading & Tone mapping" workshop effect): it skips that effect, and the
    // wallpaper was made to look right that way. Do the same, or the scene comes out darker
    // than on Windows.
    {
        static const std::regex re_mat_mul(
            R"(\b(?:vec[234]|float[234]?)\s+mul\s*\(\s*(?:in\s+)?(?:mat[234]|float[234]x[234])\s+\w+\s*,)");
        if (! builtin && std::regex_search(sd_units[1].src, re_mat_mul)) {
            LOG_INFO("shader '%s' defines mul(matrix, vector); skipped as on Windows", wpmat.shader.c_str());
            return false;
        }
    }
    std::vector<WPShaderTexInfo>                 texinfos;
    std::unordered_map<std::string, ImageHeader> texHeaders;
    for (const auto& el : wpmat.textures) {
        if (el.empty()) {
            texinfos.push_back({ false });
        } else if (! IsSpecTex(el)) {
            const auto& texh = pScene->imageParser->ParseHeader(el);
            texHeaders[el]   = texh;
            if (texh.extraHeader.count("compo1") == 0) {
                texinfos.push_back({ false });
                continue;
            }
            texinfos.push_back({ true,
                                 {
                                     (bool)texh.extraHeader.at("compo1").val,
                                     (bool)texh.extraHeader.at("compo2").val,
                                     (bool)texh.extraHeader.at("compo3").val,
                                 } });
        } else
            texinfos.push_back({ true });
    }

    for (auto& unit : sd_units) {
        unit.src = WPShaderParser::PreShaderSrc(vfs, unit.src, pWPShaderInfo, texinfos);
    }

    shader->default_uniforms = pWPShaderInfo->svs;

    for (const auto& el : wpmat.combos) {
        pWPShaderInfo->combos[el.first] = std::to_string(el.second);
    }

    auto textures = wpmat.textures;
    if (pWPShaderInfo->defTexs.size() > 0) {
        for (auto& t : pWPShaderInfo->defTexs) {
            if (textures.size() > t.first) {
                if (! textures.at(t.first).empty()) continue;
            } else {
                textures.resize(t.first + 1);
            }
            textures[t.first] = t.second;
        }
    }

    for (usize i = 0; i < textures.size(); i++) {
        std::string name = textures.at(i);
        ParseSpecTexName(name, wpmat, *pWPShaderInfo);
        material.textures.push_back(name);
        material.defines.push_back("g_Texture" + std::to_string(i));
        if (name.empty()) {
            continue;
        }

        std::array<i32, 4> resolution {};
        if (IsSpecTex(name)) {
            if (IsSpecLinkTex(name)) {
                svData.renderTargets.push_back({ i, name });
            } else if (pScene->renderTargets.count(name) == 0) {
                LOG_ERROR("%s not found in render targets", name.c_str());
            } else {
                svData.renderTargets.push_back({ i, name });
                const auto& rt = pScene->renderTargets.at(name);
                resolution     = { rt.width, rt.height, rt.width, rt.height };
            }
        } else {
            const ImageHeader& texh = texHeaders.count(name) == 0
                                          ? pScene->imageParser->ParseHeader(name)
                                          : texHeaders.at(name);
            if (i == 0) {
                if (texh.format == TextureFormat::R8)
                    pWPShaderInfo->combos["TEX0FORMAT"] = "FORMAT_R8";
                else if (texh.format == TextureFormat::RG8)
                    pWPShaderInfo->combos["TEX0FORMAT"] = "FORMAT_RG88";
            } else {
                // Mural: shaders decode two-channel normal maps and masks by the format
                // of their texture (TEX1FORMAT == FORMAT_RG88 ...)
                int fmt = -1;
                switch (texh.format) {
                case TextureFormat::RGBA8: fmt = 0; break;
                case TextureFormat::BC3: fmt = 4; break;
                case TextureFormat::BC2: fmt = 6; break;
                case TextureFormat::BC1: fmt = 7; break;
                case TextureFormat::RG8: fmt = 8; break;
                case TextureFormat::R8: fmt = 9; break;
                default: break;
                }
                if (fmt >= 0)
                    pWPShaderInfo->combos["TEX" + std::to_string(i) + "FORMAT"] =
                        std::to_string(fmt);
            }
            if (texh.mipmap_larger) {
                resolution = { texh.width, texh.height, texh.mapWidth, texh.mapHeight };
            } else {
                resolution = { texh.mapWidth, texh.mapHeight, texh.mapWidth, texh.mapHeight };
            }

            if (pScene->textures.count(name) == 0) {
                SceneTexture stex;
                stex.sample = texh.sample;
                stex.url    = name;
                if (texh.isSprite) {
                    stex.isSprite   = texh.isSprite;
                    stex.spriteAnim = texh.spriteAnim;
                }
                pScene->textures[name] = stex;
            }
            if ((pScene->textures.at(name)).isSprite) {
                material.hasSprite = true;
                const auto& f1     = texh.spriteAnim.GetCurFrame();
                if (wpmat.shader == "genericparticle" || wpmat.shader == "genericropeparticle") {
                    pWPShaderInfo->combos["SPRITESHEET"] = "1";
                    pWPShaderInfo->combos["THICKFORMAT"] = "1";
                    if (algorism::IsPowOfTwo((u32)texh.width) &&
                        algorism::IsPowOfTwo((u32)texh.height)) {
                        pWPShaderInfo->combos["SPRITESHEETBLENDNPOT"] = "1";
                        resolution[2] = resolution[0] - resolution[0] % (int)f1.width;
                        resolution[3] = resolution[1] - resolution[1] % (int)f1.height;
                    }
                    materialShader.constValues["g_RenderVar1"] = std::array {
                        f1.xAxis[0], f1.yAxis[1], (float)(texh.spriteAnim.numFrames()), f1.rate
                    };
                }
            }
        }
        if (! resolution.empty()) {
            const std::string gResolution = WE_GLTEX_RESOLUTION_NAMES[i];

            materialShader.constValues[gResolution] = array_cast<float>(resolution);
        }
    }
    if (exists(pWPShaderInfo->combos, "LIGHTING")) {
        // pWPShaderInfo->combos["PRELIGHTING"] =
        // pWPShaderInfo->combos.at("LIGHTING");
    }

    if (! WPShaderParser::CompileToSpv(
            pScene->scene_id, sd_units, shader->codes, vfs, pWPShaderInfo, texinfos)) {
        return false;
    }

    material.blenmode = ParseBlendMode(wpmat.blending);

    for (uint i = 0; i < material.textures.size(); i++) {
        if (! exists(sd_units[1].preprocess_info.active_tex_slots, i)) material.textures[i].clear();
    }

    for (const auto& el : pWPShaderInfo->baseConstSvs) {
        materialShader.constValues[el.first] = el.second;
    }
    material.customShader = materialShader;
    material.name         = wpmat.shader;

    return true;
}

void LoadAlignment(SceneNode& node, std::string_view align, Vector2f size) {
    Vector3f trans = node.Translate();
    size *= 0.5f;
    size.y() *= 1.0f;

    auto contains = [&](std::string_view s) {
        return align.find(s) != std::string::npos;
    };

    // topleft top center ...
    if (contains("top")) trans.y() -= size.y();
    if (contains("left")) trans.x() += size.x();
    if (contains("right")) trans.x() -= size.x();
    if (contains("bottom")) trans.y() += size.y();

    node.SetTranslate(trans);
}

void LoadConstvalue(SceneMaterial& material, const wpscene::WPMaterial& wpmat,
                    const WPShaderInfo& info, ParseContext* script_ctx = nullptr,
                    SceneNode* script_node = nullptr, i32 script_object = 0) {
    // load glname from alias and load to constvalue
    for (const auto& cs : wpmat.constantshadervalues) {
        const auto&               name  = cs.first;
        const std::vector<float>& value = cs.second;
        std::string               glname;
        if (info.alias.count(name) != 0) {
            glname = info.alias.at(name);
        } else {
            for (const auto& el : info.alias) {
                if (el.second.substr(2) == name) {
                    glname = el.second;
                    break;
                }
            }
        }
        if (glname.empty()) {
            LOG_ERROR("ShaderValue: %s not found in glsl", name.c_str());
        } else {
            material.customShader.constValues[glname] = value;
            if (script_ctx && script_node) {
                if (auto it = wpmat.constantshaderscripts.find(name);
                    it != wpmat.constantshaderscripts.end())
                    script_ctx->uniform_scripts.push_back(
                        { script_node, script_object, glname, it->second });
            }
        }
    }
}

// parse

void ParseCamera(ParseContext& context, wpscene::WPSceneGeneral& general) {
    auto& scene = *context.scene;
    // effect camera
    scene.cameras["effect"]    = std::make_shared<SceneCamera>(2, 2, -1.0f, 1.0f);
    context.effect_camera_node = std::make_shared<SceneNode>(); // at 0,0,0
    scene.cameras.at("effect")->AttatchNode(context.effect_camera_node);
    scene.sceneGraph->AppendChild(context.effect_camera_node);

    // global camera. Zoom crops the ortho camera; perspective keeps the unscaled
    // ortho aspect and height (see CameraExtentsForFill for the fill-mode path).
    scene.camera_zoom = general.zoom;
    const auto cam    = OrthoCameraForZoom(context.ortho_w, context.ortho_h, general.zoom);
    scene.cameras["global"] =
        std::make_shared<SceneCamera>(cam.width, cam.height, -5000.0f, 5000.0f);
    scene.activeCamera = scene.cameras.at("global").get();
    Vector3f cori { cam.center_x, cam.center_y, 0 }, cscale { 1.0f, 1.0f, 1.0f },
        cangle(Vector3f::Zero());

    context.global_camera_node = std::make_shared<SceneNode>(cori, cscale, cangle);
    scene.activeCamera->AttatchNode(context.global_camera_node);
    scene.sceneGraph->AppendChild(context.global_camera_node);

    scene.cameras["global_perspective"] =
        std::make_shared<SceneCamera>((float)context.ortho_w / (float)context.ortho_h,
                                      general.nearz,
                                      general.farz,
                                      algorism::CalculatePersperctiveFov(1000.0f, context.ortho_h));

    Vector3f cperori                       = cori;
    cperori[2]                             = 1000.0f;
    context.global_perspective_camera_node = std::make_shared<SceneNode>(cperori, cscale, cangle);
    scene.cameras["global_perspective"]->AttatchNode(context.global_perspective_camera_node);
    scene.sceneGraph->AppendChild(context.global_perspective_camera_node);
}

void InitContext(ParseContext& context, fs::VFS& vfs, wpscene::WPScene& sc) {
    context.scene            = std::make_shared<Scene>();
    context.vfs              = &vfs;
    auto& scene              = *context.scene;
    scene.imageParser        = std::make_unique<WPTexImageParser>(&vfs);
    scene.paritileSys->gener = std::make_unique<WPParticleRawGener>();
    scene.shaderValueUpdater = std::make_unique<WPShaderValueUpdater>(&scene);
    GenCardMesh(scene.default_effect_mesh, { 2, 2 });
    context.shader_updater = static_cast<WPShaderValueUpdater*>(scene.shaderValueUpdater.get());

    scene.clearColor = sc.general.clearcolor;
    scene.ortho[0]   = sc.general.orthogonalprojection.width;
    scene.ortho[1]   = sc.general.orthogonalprojection.height;
    context.ortho_w  = scene.ortho[0];
    context.ortho_h  = scene.ortho[1];

    {
        auto& gb              = context.global_base_uniforms;
        gb["g_ViewUp"]        = std::array { 0.0f, 1.0f, 0.0f };
        gb["g_ViewRight"]     = std::array { 1.0f, 0.0f, 0.0f };
        gb["g_ViewForward"]   = std::array { 0.0f, 0.0f, -1.0f };
        gb["g_EyePosition"]   = std::array { 0.0f, 0.0f, 0.0f };
        gb["g_TexelSize"]     = std::array { 1.0f / 1920.0f, 1.0f / 1080.0f };
        gb["g_TexelSizeHalf"] = std::array { 1.0f / 1920.0f / 2.0f, 1.0f / 1080.0f / 2.0f };

        gb["g_LightAmbientColor"] = sc.general.ambientcolor;
        gb["g_NormalModelMatrix"] = ShaderValue::fromMatrix(Matrix4f::Identity());
    }

    {
        WPCameraParallax cam_para;
        cam_para.enable         = sc.general.cameraparallax;
        cam_para.amount         = sc.general.cameraparallaxamount;
        cam_para.delay          = sc.general.cameraparallaxdelay;
        cam_para.mouseinfluence = sc.general.cameraparallaxmouseinfluence;
        context.shader_updater->SetCameraParallax(cam_para);
    }
}

std::shared_ptr<SceneNode> ParseImageObj(ParseContext& context, wpscene::WPImageObject& img_obj) {
    auto& wpimgobj = img_obj;
    auto& vfs      = *context.vfs;

    // Invisible nodes are processed as offscreen dependency nodes:
    // their output is written to a per-node RT (not the main scene output) so
    // that compose layers can reference it via _rt_imageLayerComposite_XXX_a → _rt_link_XXX.
    // A hidden layer that other layers sample is drawn into its own buffer only. In a scene with
    // scripts a hidden layer may be shown later, so it is drawn normally and just kept off screen
    // until then.
    bool isOffscreen = ! wpimgobj.visible &&
                       (context.link_targets.count(wpimgobj.id) > 0 || ! context.has_scripts ||
                        context.is3d);

    // coloBlendMode load passthrough manaully
    if (wpimgobj.colorBlendMode != 0) {
        wpscene::WPImageEffect colorEffect;
        wpscene::WPMaterial    colorMat;
        nlohmann::json         json;
        if (! PARSE_JSON(fs::GetFileContent(vfs, "/assets/materials/util/effectpassthrough.json"),
                         json))
            return nullptr;
        colorMat.FromJson(json);
        colorMat.combos["BONECOUNT"] = 1;
        colorMat.combos["BLENDMODE"] = wpimgobj.colorBlendMode;
        colorMat.blending            = "disabled";
        colorEffect.materials.push_back(colorMat);
        wpimgobj.effects.push_back(colorEffect);
    }

    // Mural: a layer that others link to keeps its effect result in its own buffer and gets a
    // passthrough effect that draws that result on screen (see SceneImageEffectLayer).
    // A colorBlendMode layer already ends with the passthrough that blends it onto the screen;
    // its link texture is the result before that blend (the screen isn't part of the layer).
    const bool isLinkTarget = context.link_targets.count(wpimgobj.id) > 0;
    if (isLinkTarget && wpimgobj.colorBlendMode == 0) {
        wpscene::WPImageEffect passEffect;
        wpscene::WPMaterial    passMat;
        nlohmann::json         json;
        if (PARSE_JSON(fs::GetFileContent(vfs, "/assets/materials/util/effectpassthrough.json"),
                       json)) {
            passMat.FromJson(json);
            passMat.combos["BONECOUNT"] = 1;
            passMat.blending            = "disabled";
            passEffect.name             = "mural-link-composite";
            passEffect.materials.push_back(passMat);
            wpimgobj.effects.push_back(passEffect);
        }
    }

    // Count effects after colorBlendMode may have added one
    int32_t count_eff = 0;
    for (const auto& wpeffobj : wpimgobj.effects) {
        if (wpeffobj.visible) count_eff++;
    }
    bool hasEffect = count_eff > 0;
    // skip no effect fullscreen layer
    if (! hasEffect && wpimgobj.fullscreen) {
        return nullptr;
    }

    bool hasPuppet = ! wpimgobj.puppet.empty();
    (void)hasPuppet;

    bool isCompose = (wpimgobj.image == "models/util/composelayer.json");
    // skip no effect compose layer
    // it's not the correct behaviour, but do it for now
    if (! hasEffect && isCompose) {
        return nullptr;
    }

    std::unique_ptr<WPMdl> puppet;
    if (! wpimgobj.puppet.empty()) {
        puppet = std::make_unique<WPMdl>();
        if (! WPMdlParser::Parse(wpimgobj.puppet, vfs, *puppet)) {
            LOG_ERROR("parse puppet failed: %s", wpimgobj.puppet.c_str());
            puppet = nullptr;
        } else if (puppet->puppet->bones.size() == 0) {
            LOG_ERROR("puppet has no bones: %s", wpimgobj.puppet.c_str());
            puppet = nullptr;
        }
    }

    // wpimgobj.origin[1] = context.ortho_h - wpimgobj.origin[1];
    auto spImgNode = std::make_shared<SceneNode>(Vector3f(wpimgobj.origin.data()),
                                                 Vector3f(wpimgobj.scale.data()),
                                                 Vector3f(wpimgobj.angles.data()));
    LoadAlignment(*spImgNode, wpimgobj.alignment, { wpimgobj.size[0], wpimgobj.size[1] });
    spImgNode->ID() = wpimgobj.id;
    spImgNode->SetOffscreen(isOffscreen);
    if (! wpimgobj.visible && ! isOffscreen) spImgNode->SetVisible(false);

    SceneMaterial     material;
    WPShaderValueData svData;
    svData.useIdentityModelTransform = hasEffect && ! isCompose;

    ShaderValueMap baseConstSvs = context.global_base_uniforms;
    WPShaderInfo   shaderInfo;
    {
        if (! hasEffect) {
            svData.parallaxDepth = { wpimgobj.parallaxDepth[0], wpimgobj.parallaxDepth[1] };
            if (puppet) {
                WPMdlParser::AddPuppetShaderInfo(shaderInfo, *puppet);
            }
        }

        baseConstSvs["g_Color4"] = std::array<float, 4> {
            wpimgobj.color[0], wpimgobj.color[1], wpimgobj.color[2], wpimgobj.alpha
        };
        baseConstSvs["g_Color"]      = wpimgobj.color;
        baseConstSvs["g_Alpha"]      = wpimgobj.alpha;
        baseConstSvs["g_UserAlpha"]  = wpimgobj.alpha;
        baseConstSvs["g_Brightness"] = wpimgobj.brightness;

        shaderInfo.baseConstSvs = baseConstSvs;

        if (! LoadMaterial(vfs,
                           wpimgobj.material,
                           context.scene.get(),
                           spImgNode.get(),
                           &material,
                           &svData,
                           &shaderInfo)) {
            LOG_ERROR(
                "load imageobj id=%d '%s' material failed", wpimgobj.id, wpimgobj.name.c_str());
            return nullptr;
        };
        LoadConstvalue(material, wpimgobj.material, shaderInfo, &context, spImgNode.get(), wpimgobj.id);
    }

    for (const auto& cs : wpimgobj.material.constantshadervalues) {
        const auto&               name  = cs.first;
        const std::vector<float>& value = cs.second;
        std::string               glname;
        if (shaderInfo.alias.count(name) != 0) {
            glname = shaderInfo.alias.at(name);
        } else {
            for (const auto& el : shaderInfo.alias) {
                if (el.second.substr(2) == name) {
                    glname = el.second;
                    break;
                }
            }
        }
        if (glname.empty()) {
            LOG_ERROR("ShaderValue: %s not found in glsl", name.c_str());
        } else {
            material.customShader.constValues[glname] = value;
        }
    }

    // mesh
    SceneMesh effct_final_mesh {};
    auto      spMesh = std::make_shared<SceneMesh>();
    auto&     mesh   = *spMesh;

    {
        // deal with pow of 2
        std::array<float, 2> mapRate { 1.0f, 1.0f };
        if (! wpimgobj.nopadding &&
            exists(material.customShader.constValues, WE_GLTEX_RESOLUTION_NAMES[0])) {
            const auto& r = material.customShader.constValues.at(WE_GLTEX_RESOLUTION_NAMES[0]);
            mapRate       = { r[2] / r[0], r[3] / r[1] };
        }

        if (puppet) {
            if (hasEffect) {
                GenCardMesh(
                    mesh, { (uint16_t)wpimgobj.size[0], (uint16_t)wpimgobj.size[1] }, mapRate);
                WPMdlParser::GenPuppetMesh(effct_final_mesh, *puppet, wpimgobj.puppet_layers);

                wpscene::WPImageEffect puppet_effect;
                wpscene::WPMaterial    puppet_mat;
                puppet_mat             = wpimgobj.material;
                puppet_mat.textures[0] = "";
                WPMdlParser::AddPuppetMatInfo(puppet_mat, *puppet);
                puppet_effect.materials.push_back(puppet_mat);
                wpimgobj.effects.push_back(puppet_effect);
            } else {
                svData.puppet_layer = WPPuppetLayer(puppet->puppet);
                svData.puppet_layer.prepared(wpimgobj.puppet_layers);
                WPMdlParser::GenPuppetMesh(mesh, *puppet, wpimgobj.puppet_layers);
            }
        }
        if (! puppet) {
            GenCardMesh(mesh, { (uint16_t)wpimgobj.size[0], (uint16_t)wpimgobj.size[1] }, mapRate);
            GenCardMesh(effct_final_mesh,
                        { (uint16_t)wpimgobj.size[0], (uint16_t)wpimgobj.size[1] });
        }
    }
    // material blendmode for last step to use
    auto imgBlendMode = material.blenmode;
    // disable img material blend, as it's the first effect node now
    if (hasEffect) {
        material.blenmode = BlendMode::Normal;
    }
    mesh.AddMaterial(std::move(material));
    spImgNode->AddMesh(spMesh);

    context.shader_updater->SetNodeData(spImgNode.get(), svData);
    if (hasEffect) {
        auto& scene = *context.scene;
        // currently use addr for unique
        std::string nodeAddr = getAddr(spImgNode.get());
        // set camera to attatch effect
        if (isCompose) {
            scene.cameras[nodeAddr] =
                std::make_shared<SceneCamera>((int32_t)scene.activeCamera->Width(),
                                              (int32_t)scene.activeCamera->Height(),
                                              -1.0f,
                                              1.0f);
            scene.cameras.at(nodeAddr)->AttatchNode(scene.activeCamera->GetAttachedNode());
            if (scene.linkedCameras.count("global") == 0) scene.linkedCameras["global"] = {};
            scene.linkedCameras.at("global").push_back(nodeAddr);
        } else {
            // applly scale to crop
            i32 w                   = (i32)wpimgobj.size[0];
            i32 h                   = (i32)wpimgobj.size[1];
            scene.cameras[nodeAddr] = std::make_shared<SceneCamera>(w, h, -1.0f, 1.0f);
            scene.cameras.at(nodeAddr)->AttatchNode(context.effect_camera_node);
        }
        spImgNode->SetCamera(nodeAddr);
        std::string effect_ppong_a, effect_ppong_b;
        effect_ppong_a = WE_EFFECT_PPONG_PREFIX_A.data() + nodeAddr;
        effect_ppong_b = WE_EFFECT_PPONG_PREFIX_B.data() + nodeAddr;
        // set image effect
        auto imgEffectLayer = std::make_shared<SceneImageEffectLayer>(
            spImgNode.get(), wpimgobj.size[0], wpimgobj.size[1], effect_ppong_a, effect_ppong_b);
        {
            imgEffectLayer->SetFinalBlend(imgBlendMode);
            imgEffectLayer->SetOffscreen(isOffscreen);
            imgEffectLayer->SetLinkSource(isLinkTarget);
            imgEffectLayer->FinalMesh().ChangeMeshDataFrom(effct_final_mesh);
            scene.cameras.at(nodeAddr)->AttatchImgEffect(imgEffectLayer);
        }
        // set renderTarget for ping-pong operate
        {
            scene.renderTargets[effect_ppong_a] = {
                .width      = (uint16_t)wpimgobj.size[0],
                .height     = (uint16_t)wpimgobj.size[1],
                .allowReuse = true,
            };
            if (wpimgobj.fullscreen) {
                scene.renderTargets[effect_ppong_a].bind = { .enable = true, .screen = true };
            }
            // Mural: a linked layer's result is read by a later layer; its buffers must not be
            // shared with other layers in between.
            if (isLinkTarget) scene.renderTargets[effect_ppong_a].allowReuse = false;
            scene.renderTargets[effect_ppong_a].shown_scale =
                std::max(std::abs(wpimgobj.scale[0]), std::abs(wpimgobj.scale[1]));
            scene.renderTargets[effect_ppong_b] = scene.renderTargets.at(effect_ppong_a);
            if (isOffscreen) {
                // Dedicated RT for the final output of invisible dependency nodes.
                scene.renderTargets[GenOffscreenRT(wpimgobj.id)] =
                    scene.renderTargets.at(effect_ppong_a);
            }
        }

        int32_t i_eff = -1;
        for (const auto& wpeffobj : wpimgobj.effects) {
            i_eff++;
            if (! wpeffobj.visible) {
                i_eff--;
                continue;
            }
            std::shared_ptr<SceneImageEffect> imgEffect = std::make_shared<SceneImageEffect>();

            // this will be replace when resolve, use here to get rt info
            const std::string inRT { effect_ppong_a };

            // fbo name map and effect command
            std::string effaddr = getAddr(imgEffectLayer.get());

            std::unordered_map<std::string, std::string> fboMap;
            {
                fboMap["previous"] = inRT;
                for (usize i = 0; i < wpeffobj.fbos.size(); i++) {
                    const auto& wpfbo  = wpeffobj.fbos.at(i);
                    std::string rtname = wpfbo.name + "_" + effaddr;
                    if (wpimgobj.fullscreen) {
                        scene.renderTargets[rtname]      = { 2, 2, true };
                        scene.renderTargets[rtname].bind = {
                            .enable = true,
                            .screen = true,
                            .scale  = 1.0 / wpfbo.scale,
                        };
                    } else {
                        // i+2 for not override object's rt
                        scene.renderTargets[rtname] = {
                            .width      = (uint16_t)(wpimgobj.size[0] / (float)wpfbo.scale),
                            .height     = (uint16_t)(wpimgobj.size[1] / (float)wpfbo.scale),
                            .allowReuse = true
                        };

                    }
                    fboMap[wpfbo.name] = rtname;
                }
            }
            // load! effect commands
            {
                for (const auto& el : wpeffobj.commands) {
                    SceneImageEffect::CmdType cmdType;
                    if (el.command == "copy") {
                        cmdType = SceneImageEffect::CmdType::Copy;
                    } else if (el.command == "swap") {
                        cmdType = SceneImageEffect::CmdType::Swap;
                    } else {
                        LOG_ERROR("Unknown effect command: %s", el.command.c_str());
                        continue;
                    }
                    if (fboMap.count(el.target) + fboMap.count(el.source) < 2) {
                        LOG_ERROR("Unknown effect command dst or src: %s %s",
                                  el.target.c_str(),
                                  el.source.c_str());
                        continue;
                    }
                    imgEffect->commands.push_back({ .cmd      = cmdType,
                                                    .dst      = fboMap[el.target],
                                                    .src      = fboMap[el.source],
                                                    .afterpos = el.afterpos });
                }
            }

            bool eff_mat_ok { true };

            for (usize i_mat = 0; i_mat < wpeffobj.materials.size(); i_mat++) {
                wpscene::WPMaterial wpmat = wpeffobj.materials.at(i_mat);
                std::string         matOutRT { WE_EFFECT_PPONG_PREFIX_B };
                if (wpeffobj.passes.size() > i_mat) {
                    const auto& wppass = wpeffobj.passes.at(i_mat);
                    wpmat.MergePass(wppass);
                    // Set rendertarget, in and out
                    for (const auto& el : wppass.bind) {
                        if (fboMap.count(el.name) == 0) {
                            LOG_ERROR("fbo %s not found", el.name.c_str());
                            continue;
                        }
                        if (wpmat.textures.size() <= (usize)el.index)
                            wpmat.textures.resize((usize)el.index + 1);
                        wpmat.textures[(usize)el.index] = fboMap[el.name];
                    }
                    if (! wppass.target.empty()) {
                        if (fboMap.count(wppass.target) == 0) {
                            LOG_ERROR("fbo %s not found", wppass.target.c_str());
                        } else {
                            matOutRT = fboMap.at(wppass.target);
                        }
                    }
                }
                if (wpmat.textures.size() == 0) wpmat.textures.resize(1);
                if (wpmat.textures.at(0).empty()) {
                    wpmat.textures[0] = inRT;
                }
                auto         spEffNode  = std::make_shared<SceneNode>();
                std::string  effmataddr = getAddr(spEffNode.get());
                WPShaderInfo wpEffShaderInfo;
                wpEffShaderInfo.baseConstSvs = baseConstSvs;
                wpEffShaderInfo.baseConstSvs["g_EffectTextureProjectionMatrix"] =
                    ShaderValue::fromMatrix(Eigen::Matrix4f::Identity());
                wpEffShaderInfo.baseConstSvs["g_EffectTextureProjectionMatrixInverse"] =
                    ShaderValue::fromMatrix(Eigen::Matrix4f::Identity());
                SceneMaterial     material;
                WPShaderValueData svData;
                if (! LoadMaterial(vfs,
                                   wpmat,
                                   context.scene.get(),
                                   spEffNode.get(),
                                   &material,
                                   &svData,
                                   &wpEffShaderInfo)) {
                    eff_mat_ok = false;
                    break;
                }

                // load glname from alias and load to constvalue
                LoadConstvalue(material, wpmat, wpEffShaderInfo, &context, spEffNode.get(), wpimgobj.id);
                auto spMesh = std::make_shared<SceneMesh>();
                {
                    svData.parallaxDepth = { wpimgobj.parallaxDepth[0], wpimgobj.parallaxDepth[1] };
                    if (puppet && wpmat.use_puppet) {
                        svData.puppet_layer = WPPuppetLayer(puppet->puppet);
                        svData.puppet_layer.prepared(wpimgobj.puppet_layers);
                    }
                }
                spMesh->AddMaterial(std::move(material));
                spEffNode->AddMesh(spMesh);

                context.shader_updater->SetNodeData(spEffNode.get(), svData);
                imgEffect->nodes.push_back({ matOutRT, spEffNode });
            }

            if (eff_mat_ok)
                imgEffectLayer->AddEffect(imgEffect);
            else {
                LOG_ERROR("effect \'%s\' failed to load", wpeffobj.name.c_str());
            }
        }
    }
    // Invisible nodes without effects still need an offscreen RT so their output
    // can be referenced via link tex by compose layers.
    if (isOffscreen && ! hasEffect) {
        auto& scene                                      = *context.scene;
        scene.renderTargets[GenOffscreenRT(wpimgobj.id)] = {
            .width      = (uint16_t)wpimgobj.size[0],
            .height     = (uint16_t)wpimgobj.size[1],
            .allowReuse = true,
        };
    }
    return spImgNode;
}

struct ParticleChildPtr {
    wpscene::ParticleChild* child { nullptr };
    SceneNode*              node_parent { nullptr };
    ParticleSubSystem*      particle_parent { nullptr };

    i32 max_instancecount { 1 };
};

std::shared_ptr<SceneNode> ParseParticleObj(ParseContext&                     context,
                                            wpscene::WPParticleObject&        wppartobj,
                                            ParticleChildPtr                  child_ptr  = {},
                                            std::optional<WPSpectrum16Script> rateScript = {}) {
    if (! wppartobj.visible) return nullptr;

    struct ChildData {
        ChildData() = default;
        ChildData(const wpscene::ParticleChild& o)
            : type(o.type),
              maxcount(o.maxcount),
              controlpointstartindex(o.controlpointstartindex),
              probability(o.probability) {}
        std::string type { "static" };
        i32         maxcount { 20 };
        i32         controlpointstartindex { 0 };
        float       probability { 1.0f };
    };

    wpscene::Particle*         p_particle_obj { nullptr };
    std::shared_ptr<SceneNode> spNode;
    ChildData                  child_data;

    bool is_child = child_ptr.child != nullptr;
    if (is_child) {
        p_particle_obj = &(child_ptr.child->obj);
        spNode         = std::make_shared<SceneNode>(Vector3f(child_ptr.child->origin.data()),
                                                     Vector3f(child_ptr.child->scale.data()),
                                                     Vector3f(child_ptr.child->angles.data()));
        child_data     = ChildData(*child_ptr.child);

        child_ptr.max_instancecount *= child_data.maxcount;

    } else {
        p_particle_obj = &wppartobj.particleObj;
        spNode         = std::make_shared<SceneNode>(Vector3f(wppartobj.origin.data()),
                                                     Vector3f(wppartobj.scale.data()),
                                                     Vector3f(wppartobj.angles.data()));
    }

    wpscene::ParticleInstanceoverride override = wppartobj.instanceoverride;

    auto& particle_obj = *p_particle_obj;
    auto& vfs          = *context.vfs;

    if (particle_obj.renderers.empty()) {
        LOG_ERROR("particle '%s' has no renderers, skipping", wppartobj.name.c_str());
        return nullptr;
    }
    auto wppartRenderer = particle_obj.renderers.at(0);
    bool render_rope    = sstart_with(wppartRenderer.name, "rope");
    bool hastrail       = send_with(wppartRenderer.name, "trail");

    if (render_rope) particle_obj.material.shader = "genericropeparticle";

    // wppartobj.origin[1] = context.ortho_h - wppartobj.origin[1];

    if (particle_obj.flags[wpscene::Particle::FlagEnum::perspective]) {
        spNode->SetCamera("global_perspective");
    }

    SceneMaterial     material;
    WPShaderValueData svData;

    if (! is_child) {
        svData.parallaxDepth = { wppartobj.parallaxDepth[0], wppartobj.parallaxDepth[1] };
    }

    WPShaderInfo shaderInfo;
    shaderInfo.baseConstSvs                         = context.global_base_uniforms;
    shaderInfo.baseConstSvs["g_OrientationUp"]      = std::array { 0.0f, 1.0f, 0.0f };
    shaderInfo.baseConstSvs["g_OrientationRight"]   = std::array { 1.0f, 0.0f, 0.0f };
    shaderInfo.baseConstSvs["g_OrientationForward"] = std::array { 0.0f, 0.0f, 1.0f };
    shaderInfo.baseConstSvs["g_ViewUp"]             = std::array { 0.0f, 1.0f, 0.0f };
    shaderInfo.baseConstSvs["g_ViewRight"]          = std::array { 1.0f, 0.0f, 0.0f };

    u32 maxcount = particle_obj.maxcount;
    maxcount     = std::min(maxcount, 20000u);

    if (hastrail) {
        double in_SegmentUVTimeOffset           = 0.0;
        double in_SegmentMaxCount               = maxcount - 1.0;
        shaderInfo.baseConstSvs["g_RenderVar0"] = std::array {
            (float)wppartRenderer.length,
            (float)wppartRenderer.maxlength,
            (float)in_SegmentUVTimeOffset,
            (float)in_SegmentMaxCount,
        };
        shaderInfo.combos["THICKFORMAT"]   = "1";
        shaderInfo.combos["TRAILRENDERER"] = "1";
    }

    if (! particle_obj.flags[wpscene::Particle::FlagEnum::spritenoframeblending]) {
        shaderInfo.combos["SPRITESHEETBLEND"] = "1";
    }

    bool mat_ok = false;
    try {
        mat_ok = LoadMaterial(vfs,
                              particle_obj.material,
                              context.scene.get(),
                              spNode.get(),
                              &material,
                              &svData,
                              &shaderInfo);
    } catch (const std::exception& e) {
        LOG_ERROR("load particleobj '%s' material exception: %s", wppartobj.name.c_str(), e.what());
    }
    if (! mat_ok) {
        LOG_ERROR("load particleobj '%s' material faild", wppartobj.name.c_str());
        return nullptr;
    }
    LoadConstvalue(material, particle_obj.material, shaderInfo);
    auto  spMesh             = std::make_shared<SceneMesh>(true);
    auto& mesh               = *spMesh;
    auto  animationmode      = ToAnimMode(particle_obj.animationmode);
    auto  sequencemultiplier = particle_obj.sequencemultiplier;
    bool  hasSprite          = material.hasSprite;
    (void)hasSprite;

    bool thick_format = material.hasSprite || hastrail;
    {
        u32 mesh_maxcount = maxcount * (u32)child_ptr.max_instancecount;
        if (render_rope)
            SetRopeParticleMesh(mesh, particle_obj, mesh_maxcount, thick_format);
        else
            SetParticleMesh(mesh, particle_obj, mesh_maxcount, thick_format);
    }

    auto particleSub = std::make_unique<ParticleSubSystem>(
        *context.scene->paritileSys,
        spMesh,
        maxcount,
        override.rate,
        child_data.maxcount,
        child_data.probability,
        ParseSpawnType(child_data.type),
        [=](const Particle& p, const ParticleRawGenSpec& spec) {
            auto& lifetime = *(spec.lifetime);
            if (lifetime <= 0.0f) {
                lifetime = 0.0f;
                return;
            }
            switch (animationmode) {
            case ParticleAnimationMode::RANDOMONE: lifetime = std::floor(p.init.lifetime); break;
            case ParticleAnimationMode::SEQUENCE:
                lifetime = (1.0f - (p.lifetime / p.init.lifetime)) * sequencemultiplier;
                break;
            }
        });

    if (particle_obj.starttime > 0) particleSub->SetPrewarm((double)particle_obj.starttime);
    LoadEmitter(*particleSub, particle_obj, override.count, render_rope);
    LoadInitializer(*particleSub, particle_obj, override);
    LoadOperator(*particleSub, particle_obj, override);
    if (LoadControlPoint(*particleSub, particle_obj, override,
                         is_child ? Eigen::Vector3d::Zero()
                                  : Eigen::Vector3d { array_cast<double>(wppartobj.origin).data() },
                         is_child ? Eigen::Vector3d::Ones()
                                  : Eigen::Vector3d { array_cast<double>(wppartobj.scale).data() }))
        context.shader_updater->SetParticleMouseLinked(true);

    mesh.AddMaterial(std::move(material));
    spNode->AddMesh(spMesh);
    context.shader_updater->SetNodeData(spNode.get(), svData);

    for (auto& child : particle_obj.children) {
        ParseParticleObj(context,
                         wppartobj,
                         {
                             .child             = &child,
                             .node_parent       = spNode.get(),
                             .particle_parent   = particleSub.get(),
                             .max_instancecount = child_ptr.max_instancecount,
                         });
    }

    if (rateScript) {
        auto* target = particleSub.get();
        context.shader_updater->AddAudioUpdate([target, rate = override.rate, script = *rateScript](
                                                   const auto& average, float dt) mutable {
            target->SetRate(rate * script.Update(average, dt));
        });
    }
    if (is_child)
        child_ptr.particle_parent->AddChild(std::move(particleSub));
    else
        context.scene->paritileSys->subsystems.emplace_back(std::move(particleSub));

    if (is_child) child_ptr.node_parent->AppendChild(spNode);
    return spNode;
}

std::shared_ptr<SceneNode> ParseLightObj(ParseContext& context, wpscene::WPLightObject& light_obj) {
    auto node = std::make_shared<SceneNode>(Vector3f(light_obj.origin.data()),
                                            Vector3f(light_obj.scale.data()),
                                            Vector3f(light_obj.angles.data()));

    context.scene->lights.emplace_back(std::make_unique<SceneLight>(
        Vector3f(light_obj.color.data()), light_obj.radius, light_obj.intensity));

    auto& light = *(context.scene->lights.back());
    light.setNode(node);
    // Mural: types for 3D lighting
    const auto& t = light_obj.light;
    if (t == "ldirectional" || t == "directional") light.setType(SceneLight::Type::Directional);
    else if (t == "lspot" || t == "spot") light.setType(SceneLight::Type::Spot);
    else if (t == "ltube" || t == "tube") light.setType(SceneLight::Type::Tube);
    light.setExponent(light_obj.exponent);
    light.setConeAngle(light_obj.coneangle);
    node->SetVisible(light_obj.visible);
    context.shader_updater->Scene3D(); // lights are evaluated there every frame

    return node;
}

// Mural: a 3D model object. One child node per mesh, each with its own material.
std::shared_ptr<SceneNode> ParseModelObj(ParseContext& context, wpscene::WPModelObject& obj) {
    auto& vfs = *context.vfs;
    std::shared_ptr<WPModel> model;
    if (auto it = context.models.find(obj.model); it != context.models.end()) {
        model = it->second;
    } else {
        model = std::make_shared<WPModel>();
        if (! WPMdlParser::ParseModel(obj.model, vfs, *model)) model = nullptr;
        context.models[obj.model] = model;
    }
    if (! model) return nullptr;

    auto node = std::make_shared<SceneNode>(
        Vector3f(obj.origin.data()), Vector3f(obj.scale.data()), Vector3f(obj.angles.data()));
    node->ID() = obj.id;
    node->SetVisible(obj.visible);

    auto& scene3d  = context.shader_updater->Scene3D();
    auto* instance = scene3d.AddModel(model, obj.animation_layers);
    context.model_instances[obj.id] = instance;

    for (usize mi = 0; mi < model->meshes.size(); mi++) {
        const auto& src = model->meshes[mi];
        nlohmann::json jMat;
        if (! PARSE_JSON(fs::GetFileContent(vfs, "/assets/" + src.material), jMat)) {
            LOG_ERROR("model '%s': material '%s' not found", obj.model.c_str(), src.material.c_str());
            continue;
        }
        wpscene::WPMaterial wpmat;
        if (! wpmat.FromJson(jMat)) continue;
        // Models default to an opaque, depth-tested draw.
        SceneNode::DepthState depth { .test = true, .write = true, .cull = SceneNode::Cull::Back };
        if (jMat.contains("passes") && jMat.at("passes").is_array() && ! jMat.at("passes").empty()) {
            const auto& pass = jMat.at("passes").at(0);
            if (! pass.contains("blending")) wpmat.blending = "normal";
            if (pass.contains("depthtest")) depth.test = wpmat.depthtest != "disabled";
            if (pass.contains("depthwrite")) depth.write = wpmat.depthwrite != "disabled";
            if (pass.contains("cullmode")) {
                depth.cull = wpmat.cullmode == "nocull"    ? SceneNode::Cull::None
                             : wpmat.cullmode == "reverse" ? SceneNode::Cull::Front
                                                           : SceneNode::Cull::Back;
            }
        }
        if (wpmat.blending == "alphatocoverage") wpmat.combos["NATIVEBLENDPREP"] = 2;
        const bool skinned = src.skinned && model->Skinned();
        if (skinned) {
            wpmat.combos["SKINNING"]  = 1;
            wpmat.combos["BONECOUNT"] = (i32)model->skeleton.puppet->bones.size();
        }

        auto meshNode = std::make_shared<SceneNode>();
        meshNode->SetCamera("scene3d");
        meshNode->SetDepth(depth);

        SceneMaterial     material;
        WPShaderValueData svData;
        WPShaderInfo      shaderInfo;
        ShaderValueMap    baseConstSvs = context.global_base_uniforms;
        baseConstSvs["g_Color4"] =
            std::array<float, 4> { obj.color[0], obj.color[1], obj.color[2], obj.alpha };
        baseConstSvs["g_Color"]    = obj.color;
        baseConstSvs["g_Alpha"]    = obj.alpha;
        shaderInfo.baseConstSvs    = baseConstSvs;
        if (skinned) {
            shaderInfo.combos["SKINNING"]  = "1";
            shaderInfo.combos["BONECOUNT"] = std::to_string(model->skeleton.puppet->bones.size());
        }
        if (context.shadows) shaderInfo.combos["LIGHTS_SHADOW_MAPPING"] = "1";
        // (the model's depth is drawn for soft particles even without shadows)
        if (! LoadMaterial(vfs, wpmat, context.scene.get(), meshNode.get(), &material, &svData,
                           &shaderInfo)) {
            LOG_ERROR("model '%s': material '%s' failed", obj.model.c_str(), src.material.c_str());
            continue;
        }
        for (const auto& [name, value] : wpmat.constantshadervalues) {
            std::string glname;
            if (shaderInfo.alias.count(name) != 0) glname = shaderInfo.alias.at(name);
            else {
                for (const auto& el : shaderInfo.alias) {
                    if (el.second.size() > 2 && el.second.substr(2) == name) {
                        glname = el.second;
                        break;
                    }
                }
            }
            if (! glname.empty()) material.customShader.constValues[glname] = value;
        }

        auto spMesh = std::make_shared<SceneMesh>();
        // Mural: copies of a model share one copy of its geometry (here and on the GPU)
        const auto mesh_key = std::make_pair((const void*)model.get(), (int)mi);
        if (auto cached = context.model_meshes.find(mesh_key); cached != context.model_meshes.end()) {
            spMesh->ChangeMeshDataFrom(*cached->second);
        } else {
            WPMdlParser::GenModelMesh(*spMesh, *model, mi);
            context.model_meshes[mesh_key] = spMesh;
        }
        {
            ParseContext::ReflectMesh rm;
            rm.node      = meshNode;
            rm.mesh      = spMesh;
            rm.material  = std::make_shared<SceneMaterial>(material);
            rm.data      = svData;
            rm.depth     = depth;
            rm.instance  = instance;
            rm.reflector = std::find(material.textures.begin(), material.textures.end(),
                                     std::string("_rt_Reflection")) != material.textures.end();
            double sum = 0;
            usize  n   = 0;
            for (usize v = 1; v < src.vertices.size(); v += src.stride, n++) sum += src.vertices[v];
            rm.mean_y = n ? sum / (double)n : 0.0;
            context.reflect_meshes.push_back(std::move(rm));
        }
        spMesh->AddMaterial(std::move(material));
        meshNode->AddMesh(spMesh);
        context.shader_updater->SetNodeData(meshNode.get(), svData);
        scene3d.BindMesh(meshNode.get(), instance);
        node->AppendChild(meshNode);

        // Mural: its shadow. Opaque and cut-out surfaces cast one, drawn into the shadow map
        // from the light before the scene.
        const bool opaque = depth.write && (wpmat.blending == "normal" || wpmat.blending == "disabled" ||
                                            wpmat.blending == "alphatocoverage");
        if ((context.shadows || g_mural_scene_depth) && opaque) {
            wpscene::WPMaterial smat;
            smat.shader   = "mural_shadowcaster";
            smat.blending = "normal";
            const bool cutout = wpmat.blending == "alphatocoverage";
            if (cutout && ! wpmat.textures.empty()) smat.textures = { wpmat.textures[0] };
            WPShaderInfo sinfo;
            sinfo.baseConstSvs = context.global_base_uniforms;
            if (skinned) {
                sinfo.combos["SKINNING"]  = "1";
                sinfo.combos["BONECOUNT"] = std::to_string(model->skeleton.puppet->bones.size());
            }
            if (cutout) sinfo.combos["NATIVEBLENDPREP"] = "2";
            auto              shadowNode = std::make_shared<SceneNode>();
            SceneMaterial     smaterial;
            WPShaderValueData sdata;
            if (LoadMaterial(vfs, smat, context.scene.get(), shadowNode.get(), &smaterial, &sdata, &sinfo)) {
                smaterial.blenmode = BlendMode::Normal;
                auto sMesh         = std::make_shared<SceneMesh>();
                sMesh->ChangeMeshDataFrom(*spMesh);
                sMesh->AddMaterial(std::move(smaterial));
                shadowNode->AddMesh(sMesh);
                shadowNode->SetCamera("mural_shadow");
                shadowNode->SetDepth({ .test = true, .write = true, .cull = SceneNode::Cull::None });
                shadowNode->SetShadowCaster(true);
                shadowNode->SetTransformParent(meshNode.get());
                context.shader_updater->SetNodeData(shadowNode.get(), sdata);
                scene3d.BindMesh(shadowNode.get(), instance);
                context.scene->preNodes.emplace_back(shadowNode, std::string(WE_SHADOW_ATLAS));
            }
        }
    }
    return node;
}

template<typename T>
void ParseObjectPayload(SceneObject& object, fs::VFS& vfs) {
    T wpobj {};
    if (! wpobj.FromJson(object.json, vfs)) {
        LOG_ERROR("parse scene object failed, name: %s", wpobj.name.c_str());
        return;
    }
    object.payload = std::move(wpobj);
}

// Mural: a text layer whose text is plain or set by a scene script
struct PendingText {
    SceneObject*                object;
    WPDynamicText               text;
    std::shared_ptr<float>      pointsize;
    std::optional<WPTextScript> fixed;           // a clock/date format the renderer formats
    bool                        layered { false }; // has effects or other layers sample it
};

// Mural: a text layer with effects, or one that other layers sample, is drawn into its own
// buffer first and then treated like an image layer with that buffer as its texture.
void CreateLayeredText(ParseContext& context, fs::VFS& vfs, PendingText& pending,
                       WPTextScript script) {
    auto& object = *pending.object;
    auto& scene  = *context.scene;
    if (! object.node) return;
    std::array<float, 2> size { 0, 0 };
    GET_JSON_NAME_VALUE_NOWARN(object.json, "size", size);
    float padding { 0 };
    if (auto it = object.json.find("padding"); it != object.json.end()) {
        const auto& v = it->is_object() && it->contains("value") ? it->at("value") : *it;
        try {
            padding = v.is_number() ? v.get<float>() : v.is_string() ? std::stof(v.get<std::string>()) : 0.0f;
        } catch (...) {
        }
    }

    const i32 textId   = 1000000000 + object.id;
    auto      textNode = std::make_shared<SceneNode>();
    textNode->ID()     = textId;
    textNode->SetOffscreen(true);
    textNode->SetClearOutput(true);

    nlohmann::json json = object.json;
    json["visible"]     = true; // a hidden layer is still sampled by others
    auto& textures      = static_cast<WPTexImageParser&>(*scene.imageParser);
    auto  update        = AddSceneText(
        *textNode, json, std::move(script), vfs, textures, context.text_shader, pending.pointsize);
    if (! update) return;

    // The layer box ("size") can be smaller than the text in it; Wallpaper Engine lets the text
    // overflow. Size the buffer to the text as first laid out, with room for longer strings.
    float ext_x = 0, ext_y = 0;
    if (auto* mesh = textNode->Mesh(); mesh && mesh->VertexCount() > 0) {
        const auto&  va = mesh->GetVertexArray(0);
        const float* d  = va.Data();
        for (usize i = 0; i + 4 < va.DataSize(); i += 5) {
            ext_x = std::max(ext_x, std::abs(d[i]));
            ext_y = std::max(ext_y, std::abs(d[i + 1]));
        }
    }
    const float need_w = (ext_x * 2.0f + padding * 2.0f) * 1.25f + 8.0f;
    const float need_h = (ext_y * 2.0f + padding * 2.0f) * 1.1f + 8.0f;
    const i32   w      = (i32)std::clamp(std::max(size[0], need_w), 16.0f, 4096.0f);
    const i32   h      = (i32)std::clamp(std::max(size[1], need_h), 16.0f, 4096.0f);

    const std::string cam = "textlayer_" + std::to_string(object.id);
    scene.cameras[cam]    = std::make_shared<SceneCamera>(w, h, -1.0f, 1.0f);
    scene.cameras.at(cam)->AttatchNode(context.effect_camera_node);
    textNode->SetCamera(cam);
    const std::string rt = GenOffscreenRT(textId);
    scene.renderTargets[rt] = { .width = (u16)w, .height = (u16)h, .allowReuse = false };

    WPShaderValueData data;
    data.useIdentityModelTransform = true;
    context.shader_updater->SetNodeData(textNode.get(), data);
    context.shader_updater->AddTextUpdate(std::move(update));
    object.node->AppendChild(textNode);

    wpscene::WPImageObject img;
    img.id      = object.id;
    img.name    = "text";
    img.visible = true;
    img.size    = { (float)w, (float)h };
    img.material.shader   = "genericimage2";
    img.material.blending = "translucent";
    img.material.textures = { rt };
    if (object.json.contains("effects") && object.json.at("effects").is_array()) {
        for (const auto& jE : object.json.at("effects")) {
            wpscene::WPImageEffect eff;
            if (eff.FromJson(jE, vfs)) img.effects.push_back(std::move(eff));
        }
    }
    if (auto node = ParseImageObj(context, img)) object.node->AppendChild(node);
}

// Builds the glyph atlas from the text the scripts produced, widened to the whole alphabet it
// uses (a clock's day name changes daily), then draws the layer.
void CreatePendingText(ParseContext& context, fs::VFS& vfs, PendingText& pending) {
    auto& object = *pending.object;
    if (! object.node) return;
    std::string glyphs = pending.text.glyphs + *pending.text.text;
    std::u32string seen;
    for (usize i = 0; i < glyphs.size();) {
        const unsigned char c  = (unsigned char)glyphs[i];
        char32_t            cp = c;
        int                 n  = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (n > 1) cp = c & (0xff >> (n + 1));
        for (int k = 1; k < n && i + (usize)k < glyphs.size(); k++)
            cp = (cp << 6) | ((unsigned char)glyphs[i + (usize)k] & 0x3f);
        seen.push_back(cp);
        i += (usize)n;
    }
    auto add_range = [&](char32_t a, char32_t b) {
        for (char32_t cp = a; cp <= b; cp++) {
            if (cp < 0x80) glyphs.push_back((char)cp);
            else if (cp < 0x800) {
                glyphs.push_back((char)(0xc0 | (cp >> 6)));
                glyphs.push_back((char)(0x80 | (cp & 0x3f)));
            } else {
                glyphs.push_back((char)(0xe0 | (cp >> 12)));
                glyphs.push_back((char)(0x80 | ((cp >> 6) & 0x3f)));
                glyphs.push_back((char)(0x80 | (cp & 0x3f)));
            }
        }
    };
    bool latin = false, greek = false, cyrillic = false;
    for (auto cp : seen) {
        latin |= cp >= 0x80 && cp < 0x250;
        greek |= cp >= 0x370 && cp < 0x400;
        cyrillic |= cp >= 0x400 && cp < 0x530;
    }
    if (latin) add_range(0xa0, 0x17f);
    if (greek) add_range(0x386, 0x3ce);
    if (cyrillic) add_range(0x400, 0x45f);
    pending.text.glyphs = std::move(glyphs);

    if (pending.layered) {
        CreateLayeredText(context,
                          vfs,
                          pending,
                          pending.fixed ? std::move(*pending.fixed)
                                        : WPTextScript { std::move(pending.text) });
        return;
    }

    auto& textures = static_cast<WPTexImageParser&>(*context.scene->imageParser);
    if (auto update = AddSceneText(*object.node,
                                   object.json,
                                   WPTextScript { std::move(pending.text) },
                                   vfs,
                                   textures,
                                   context.text_shader,
                                   pending.pointsize)) {
        WPShaderValueData data;
        GET_JSON_NAME_VALUE_NOWARN(object.json, "parallaxDepth", data.parallaxDepth);
        context.shader_updater->SetNodeData(object.node.get(), data);
        context.shader_updater->AddTextUpdate(std::move(update));
    }
}

// Mural: registers every layer and every {"script": ...} property with the script host and
// starts it. Scripts the renderer already emulates natively (clock/date text, audio scale,
// click sounds) are left to that code.
void SetupSceneScripts(ParseContext& context, std::vector<SceneObject>& objects,
                       const std::unordered_map<const SceneObject*, std::shared_ptr<std::string>>& text_targets,
                       const std::unordered_map<const SceneObject*, std::shared_ptr<float>>& pointsize_targets,
                       const WPUserProperties& userProps) {
    auto host = std::make_shared<WPSceneScriptHost>();
    auto vec3 = [&userProps](const nlohmann::json& j, const char* key, std::array<float, 3> fallback) {
        std::array<float, 3> v = fallback;
        if (j.contains(key)) {
            const auto& x = j.at(key);
            const nlohmann::json value =
                x.is_object() && x.contains("value") ? userProps.ResolveValue(x) : x;
            const nlohmann::json& val = value.is_object() && value.contains("value") ? value.at("value") : value;
            if (val.is_string()) {
                std::istringstream in(val.get<std::string>());
                for (auto& f : v)
                    if (! (in >> f)) break;
            } else if (val.is_number()) {
                v.fill(val.get<float>());
            }
        }
        return v;
    };
    std::vector<i32> index_of(objects.size(), -1);
    for (usize i = 0; i < objects.size(); i++) {
        const auto&                    o = objects[i];
        WPSceneScriptHost::LayerInit   init;
        GET_JSON_NAME_VALUE_NOWARN(o.json, "name", init.name);
        init.id     = o.id;
        init.node   = o.node.get();
        init.origin = vec3(o.json, "origin", { 0, 0, 0 });
        init.scale  = vec3(o.json, "scale", { 1, 1, 1 });
        init.angles = vec3(o.json, "angles", { 0, 0, 0 });
        init.color  = vec3(o.json, "color", { 1, 1, 1 });
        {
            const auto sz = vec3(o.json, "size", { 0, 0, 0 });
            init.size     = { sz[0], sz[1] };
        }
        if (o.json.contains("visible")) {
            const auto v = userProps.ResolveValue(o.json.at("visible"));
            if (v.is_boolean()) init.visible = v.get<bool>();
            else if (v.is_object() && v.contains("value") && v.at("value").is_boolean())
                init.visible = v.at("value").get<bool>();
        }
        if (o.json.contains("alpha")) {
            const auto v = userProps.ResolveValue(o.json.at("alpha"));
            if (v.is_number()) init.alpha = v.get<float>();
            else if (v.is_object() && v.contains("value") && v.at("value").is_number())
                init.alpha = v.at("value").get<float>();
        }
        if (auto t = text_targets.find(&o); t != text_targets.end()) {
            init.textTarget = t->second;
            init.text       = *t->second;
        }
        if (auto t = pointsize_targets.find(&o); t != pointsize_targets.end())
            init.pointsizeTarget = t->second;
        index_of[i] = host->AddLayer(init);
    }

    using Prop = WPSceneScriptHost::LayerProp;
    const std::array<std::pair<const char*, Prop>, 8> props { { { "origin", Prop::Origin },
                                                                { "pointsize", Prop::PointSize },
                                                                { "scale", Prop::Scale },
                                                                { "angles", Prop::Angles },
                                                                { "visible", Prop::Visible },
                                                                { "alpha", Prop::Alpha },
                                                                { "color", Prop::Color },
                                                                { "text", Prop::Text } } };
    for (usize i = 0; i < objects.size(); i++) {
        const auto& o = objects[i];
        for (const auto& [key, prop] : props) {
            auto it = o.json.find(key);
            if (it == o.json.end() || ! it->is_object() ||
                (! it->contains("script") && ! it->contains("animation")))
                continue;
            if (prop == Prop::Scale && ParseSpectrum16Script(*it, userProps)) continue;
            if (prop == Prop::Text && ParseTextScript(*it, userProps)) continue;
            if (prop == Prop::Visible && ParseSoundClickScript(*it)) continue;
            host->AddLayerScript(index_of[i], prop, *it, userProps);
        }
    }
    for (const auto& u : context.uniform_scripts) {
        host->AddUniformScript(u.node, host->FindLayerById(u.object_id), u.uniform, u.property,
                               userProps);
    }
    {
        std::map<std::string, std::vector<i32>> pools;
        for (usize i = 0; i < objects.size(); i++) {
            auto it = objects[i].json.find("__mural_pool");
            if (it == objects[i].json.end() || ! it->is_string() || ! objects[i].node) continue;
            pools[it->get<std::string>()].push_back(index_of[i]);
            objects[i].node->SetScriptAnimated();
        }
        for (auto& [path, list] : pools) host->AddLayerPool(path, std::move(list));
    }
    // Mural: scripted/animated properties of lights, models' animation layers and the scene
    using Kind = WPSceneScriptHost::ChannelKind;
    for (usize i = 0; i < objects.size(); i++) {
        auto& o = objects[i];
        if (std::holds_alternative<wpscene::WPLightObject>(o.payload) && o.node) {
            SceneLight* light = nullptr;
            for (auto& l : context.scene->lights)
                if (l->node() == o.node.get()) light = l.get();
            if (light) {
                if (auto it = o.json.find("color"); it != o.json.end())
                    host->AddChannel(index_of[i], "color", *it, Kind::Vec3,
                                     [light](const double* v, int n) {
                                         if (n >= 3) light->setColor(Vector3f((float)v[0], (float)v[1], (float)v[2]));
                                     },
                                     userProps, "L" + std::to_string(index_of[i]));
                if (auto it = o.json.find("intensity"); it != o.json.end())
                    host->AddChannel(index_of[i], "intensity", *it, Kind::Num,
                                     [light](const double* v, int) { light->setIntensity((float)v[0]); },
                                     userProps, "L" + std::to_string(index_of[i]));
            }
        }
        if (std::holds_alternative<wpscene::WPModelObject>(o.payload)) {
            auto inst = context.model_instances.find(o.id);
            auto jl   = o.json.find("animationlayers");
            if (inst != context.model_instances.end() && jl != o.json.end() && jl->is_array()) {
                WPSceneScriptHost::AnimLayerApi api;
                for (const auto& layer : *jl) api.names.push_back(layer.value("name", std::string()));
                auto* mi = inst->second;
                api.call = [mi](int idx, int op, double arg) {
                    return WPScene3D::AnimLayerOp(mi, idx, op, arg);
                };
                host->SetAnimLayers(index_of[i], std::move(api));
                for (usize k = 0; k < jl->size(); k++) {
                    const auto& layer = jl->at(k);
                    auto*       mi    = inst->second;
                    const int   src   = (int)k;
                    const std::string owner =
                        "A" + std::to_string(index_of[i]) + "_" + std::to_string(k);
                    if (auto it = layer.find("blend"); it != layer.end())
                        host->AddChannel(index_of[i], "blend", *it, Kind::Num,
                                         [mi, src](const double* v, int) {
                                             WPScene3D::SetPoseLayer(mi, src, v, nullptr);
                                         },
                                         userProps, owner);
                    if (auto it = layer.find("visible"); it != layer.end())
                        host->AddChannel(index_of[i], "visible", *it, Kind::Bool,
                                         [mi, src](const double* v, int) {
                                             const bool b = v[0] >= 0.5;
                                             WPScene3D::SetPoseLayer(mi, src, nullptr, &b);
                                         },
                                         userProps, owner);
                }
            }
        }
    }
    if (context.is3d && context.scene_json && context.scene_json->contains("general")) {
        const auto& g = context.scene_json->at("general");
        if (auto it = g.find("ambientcolor"); it != g.end()) {
            auto* s3d = &context.shader_updater->Scene3D();
            host->AddChannel(-1, "ambientcolor", *it, Kind::Vec3,
                             [s3d](const double* v, int n) {
                                 if (n >= 3) s3d->SetAmbient(Vector3f((float)v[0], (float)v[1], (float)v[2]));
                             },
                             userProps);
        }
    }
    if (! host->HasScripts()) return;

    // Passes whose output a script can change every frame must not be cached as static:
    // effect passes with scripted constants, and layers whose alpha or colour scripts may set
    // (their own property scripts, or any layer a script names). Moving, scaling and hiding
    // layers needs nothing here: those passes draw onto the screen, which is never cached,
    // and the transform change itself is picked up through SceneNode::MarkDirty.
    for (const auto& u : context.uniform_scripts) u.node->SetScriptAnimated();
    std::string all_sources;
    for (const auto& o : objects) {
        for (const auto& [key, prop] : props) {
            auto it = o.json.find(key);
            if (it == o.json.end() || ! it->is_object() || ! it->contains("script")) continue;
            const auto& src = it->at("script");
            if (src.is_string()) all_sources += src.get<std::string>();
            if ((prop == Prop::Alpha || prop == Prop::Color) && o.node) o.node->SetScriptAnimated();
        }
    }
    for (const auto& u : context.uniform_scripts) {
        auto src = u.property.find("script");
        if (src != u.property.end() && src->is_string()) all_sources += src->get<std::string>();
    }
    for (const auto& o : objects) {
        std::string name;
        GET_JSON_NAME_VALUE_NOWARN(o.json, "name", name);
        if (! o.node || name.empty()) continue;
        if (all_sources.find("\"" + name + "\"") != std::string::npos ||
            all_sources.find("'" + name + "'") != std::string::npos)
            o.node->SetScriptAnimated();
    }

    host->SetUserProperties(userProps.All());
    if (host->Start({ (float)context.ortho_w, (float)context.ortho_h })) {
        host->PrimeText(); // so pending text layers know their first text and size
        // fonts the scripts picked (a font setting in the wallpaper's properties)
        for (const auto& [layer, font] : host->FontOverrides()) {
            for (usize i = 0; i < objects.size(); i++) {
                if (index_of[i] != layer) continue;
                std::string f = font;
                // registerAsset paths are relative to the assets, like the layer's own font
                while (! f.empty() && f[0] == '/') f.erase(0, 1);
                SetSceneTextFont(&objects[i].json, f);
                LOG_INFO("text layer %d uses font %s", objects[i].id, f.c_str());
            }
        }
        context.shader_updater->SetScriptHost(std::move(host));
    }
}

// Mural: the scene's bloom (general.bloom), as Wallpaper Engine draws it: the bright parts at a
// quarter of the size, blurred across and down to an eighth, then added onto the frame.
void AddBloom(ParseContext& context, fs::VFS& vfs, const nlohmann::json& general,
              const WPUserProperties& userProps) {
    auto get = [&](const char* key) -> nlohmann::json {
        auto it = general.find(key);
        if (it == general.end()) return nullptr;
        auto v = userProps.ResolveValue(*it);
        if (v.is_object() && v.contains("value")) v = v.at("value");
        return v;
    };
    const auto on = get("bloom");
    if (! (on.is_boolean() ? on.get<bool>() : (on.is_number() && on.get<double>() != 0))) return;
    if (const char* env = std::getenv("MURAL_NO_BLOOM"); env && *env == '1') return;
    auto num = [&](const char* key, float d) {
        const auto v = get(key);
        if (v.is_number()) return v.get<float>();
        if (v.is_string()) {
            try {
                return std::stof(v.get<std::string>());
            } catch (...) {
            }
        }
        return d;
    };
    std::vector<float> tint { 1, 1, 1 };
    if (const auto t = get("bloomtint"); t.is_string()) {
        std::stringstream ss(t.get<std::string>());
        for (auto& c : tint) ss >> c;
    }
    const float strength  = num("bloomstrength", 2.0f);
    const float threshold = num("bloomthreshold", 0.65f);

    auto& scene = *context.scene;
    auto  rt    = [&](const char* name, double scale) {
        scene.renderTargets[name]      = { 2, 2, true };
        scene.renderTargets[name].bind = { .enable = true, .screen = true, .scale = scale };
    };
    rt("_rt_MuralBloomQuarter", 0.25);
    rt("_rt_MuralBloomQuarterH", 0.25);
    rt("_rt_MuralBloomEighth", 0.125);

    struct Step {
        const char*              shader;
        std::vector<std::string> textures;
        std::string              output;
    };
    const std::array<Step, 4> steps { {
        { "downsample_quarter_bloom", { std::string(SpecTex_Default) }, "_rt_MuralBloomQuarter" },
        { "blur_h_bloom", { "_rt_MuralBloomQuarter" }, "_rt_MuralBloomQuarterH" },
        { "downsample_eighth_blur_v", { "_rt_MuralBloomQuarterH" }, "_rt_MuralBloomEighth" },
        { "combine", { std::string(SpecTex_Default), "_rt_MuralBloomEighth" }, std::string(SpecTex_Default) },
    } };
    std::vector<std::pair<std::shared_ptr<SceneNode>, std::string>> nodes;
    for (const auto& step : steps) {
        wpscene::WPMaterial wpmat;
        wpmat.shader   = step.shader;
        wpmat.blending = "normal";
        wpmat.textures = step.textures;
        if (&step == &steps[0]) {
            wpmat.constantshadervalues["bloomstrength"]  = { strength };
            wpmat.constantshadervalues["bloomthreshold"] = { threshold };
            wpmat.constantshadervalues["bloomtint"]      = tint;
        }
        auto              node = std::make_shared<SceneNode>();
        WPShaderInfo      info;
        SceneMaterial     material;
        WPShaderValueData svData;
        if (! LoadMaterial(vfs, wpmat, &scene, node.get(), &material, &svData, &info)) {
            LOG_ERROR("bloom: shader %s failed, no bloom", step.shader);
            return;
        }
        LoadConstvalue(material, wpmat, info);
        material.blenmode = BlendMode::Normal;
        auto mesh         = std::make_shared<SceneMesh>();
        mesh->AddMaterial(std::move(material));
        node->AddMesh(mesh);
        mesh->ChangeMeshDataFrom(scene.default_effect_mesh);
        node->SetCamera("effect");
        context.shader_updater->SetNodeData(node.get(), svData);
        nodes.emplace_back(std::move(node), step.output);
    }
    for (auto& n : nodes) scene.postNodes.push_back(std::move(n));
    LOG_INFO("bloom on: strength %.2f threshold %.2f", strength, threshold);
}

std::shared_ptr<SceneNode> MakeTransformNode(const SceneObject& object) {
    std::array<float, 3> origin { 0.0f, 0.0f, 0.0f };
    std::array<float, 3> scale { 1.0f, 1.0f, 1.0f };
    std::array<float, 3> angles { 0.0f, 0.0f, 0.0f };
    GET_JSON_NAME_VALUE_NOWARN(object.json, "origin", origin);
    GET_JSON_NAME_VALUE_NOWARN(object.json, "scale", scale);
    GET_JSON_NAME_VALUE_NOWARN(object.json, "angles", angles);
    auto node = std::make_shared<SceneNode>(
        Vector3f(origin.data()), Vector3f(scale.data()), Vector3f(angles.data()));
    if (const auto* image = std::get_if<wpscene::WPImageObject>(&object.payload)) {
        LoadAlignment(*node, image->alignment, { image->size[0], image->size[1] });
    }
    return node;
}

void AttachObjectNodes(SceneNode& root, std::vector<SceneObject>& objects) {
    const bool has_parents =
        std::any_of(objects.begin(), objects.end(), [](const SceneObject& obj) {
            return obj.parent_id != 0;
        });
    if (has_parents) {
        std::unordered_map<i32, SceneObject*> by_id;
        for (auto& object : objects) {
            if (object.id != 0) by_id[object.id] = &object;
        }
        for (auto& object : objects) {
            const auto parent = by_id.find(object.parent_id);
            if (parent == by_id.end()) continue;
            object.parent = parent->second;
            if (! object.parent->node) object.parent->node = MakeTransformNode(*object.parent);
        }
    }

    // The flat array defines draw order. A particle object's own child passes stay with it.
    for (auto& object : objects) {
        if (! object.node) continue;
        object.node->ID() = object.id;
        root.AppendChild(object.node);
    }
    if (! has_parents) return;

    // Resolve and update from parent to child, cutting a back edge if the chain has a cycle.
    using State = SceneObject::TransformState;
    std::vector<SceneObject*> chain;
    for (auto& object : objects) {
        if (! object.node || object.state == State::Resolved) continue;
        auto* next = &object;
        while (next && next->state == State::Unresolved) {
            next->state = State::Resolving;
            chain.push_back(next);
            next = next->parent;
        }
        if (next && next->state == State::Resolving) chain.back()->parent = nullptr;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            auto& member = **it;
            if (member.parent) {
                member.node->SetTransformParent(member.parent->node.get());
            } else if (member.parent_id != 0) {
                LOG_ERROR("scene object id=%d: missing or cyclic parent %d, using scene root",
                          member.id,
                          member.parent_id);
            }
            member.node->UpdateTrans();
            member.state = State::Resolved;
        }
        chain.clear();
    }
}
} // namespace

std::shared_ptr<Scene> WPSceneParser::Parse(std::string_view scene_id, const std::string& buf,
                                            fs::VFS& vfs, audio::SoundManager& sm,
                                            const std::string& userPropsOverride) try {
    // Load user properties from project.json if available
    WPUserProperties userProps;
    const char*      projectPath =
        vfs.Contains("/project/project.json") ? "/project/project.json" : "/assets/project.json";
    if (vfs.Contains(projectPath)) {
        auto projectFile = vfs.Open(projectPath);
        if (projectFile) {
            std::string projectContent = projectFile->ReadAllStr();
            if (userProps.LoadFromProjectJson(projectContent)) {
                LOG_INFO("Loaded %s user properties", userProps.Empty() ? "no" : "some");
            }
        }
    }

    // Apply user overrides if provided
    if (! userPropsOverride.empty()) {
        LOG_INFO("Applying user properties override: %s", userPropsOverride.c_str());
        userProps.ApplyOverrides(userPropsOverride);
    }

    // Set user properties context for the duration of parsing
    UserPropertiesScope propsScope(&userProps);

    nlohmann::json json;
    if (! PARSE_JSON(buf, json)) return nullptr;
    wpscene::WPScene sc;
    if (! sc.FromJson(json) || ! json.contains("objects") || ! json.at("objects").is_array()) {
        LOG_ERROR("Invalid scene structure");
        return nullptr;
    }
    //	LOG_INFO(nlohmann::json(sc).dump(4));

    ParseContext context;

    const auto&              json_objects = json.at("objects");
    context.has_scripts = json_objects.dump().find("\"script\"") != std::string::npos;
    context.scene_json  = &json;
    {
        static const std::regex re_link(R"(_rt_imageLayerComposite_(\d+))");
        auto scan = [&](const std::string& text) {
            for (auto it = std::sregex_iterator(text.begin(), text.end(), re_link);
                 it != std::sregex_iterator();
                 ++it)
                context.link_targets.insert(std::stoi((*it)[1].str()));
        };
        for (const auto& obj : json_objects) {
            if (obj.contains("effects")) scan(obj.at("effects").dump());
            // a layer's own material can sample another layer too
            if (obj.contains("image") && obj.at("image").is_string()) {
                nlohmann::json jImage;
                if (PARSE_JSON(fs::GetFileContent(vfs, "/assets/" + obj.at("image").get<std::string>()),
                               jImage) &&
                    jImage.contains("material") && jImage.at("material").is_string())
                    scan(fs::GetFileContent(vfs, "/assets/" + jImage.at("material").get<std::string>()));
            }
        }
    }
    // Mural: layers that scripts create from an asset (thisScene.createLayer('models/x.json'))
    // are drawn from a pool of hidden clones made here; the script host hands them out.
    std::deque<nlohmann::json> pool_jsons;
    {
        static const std::regex re_create(R"(createLayer\(\s*['"]([^'"]+\.json)['"])");
        static const std::regex re_wsid(R"(__workshopId\s*=\s*['"](\d+)['"])");
        const usize             kPerPath = 128, kTotal = 512;
        i32                     next_id  = 1000000000 - 1;
        for (const auto& obj : json_objects) {
            if (! obj.is_object() || ! obj.contains("image")) continue;
            const std::string text = obj.dump();
            if (text.find("createLayer") == std::string::npos) continue;
            std::string wsid;
            std::smatch mw;
            // the dump escapes quotes; search the raw scripts instead
            std::string scripts;
            std::function<void(const nlohmann::json&)> collect = [&](const nlohmann::json& j) {
                if (j.is_object()) {
                    if (auto it = j.find("script"); it != j.end() && it->is_string())
                        scripts += it->get<std::string>();
                    for (const auto& [k, v] : j.items()) collect(v);
                } else if (j.is_array()) {
                    for (const auto& v : j) collect(v);
                }
            };
            collect(obj);
            if (std::regex_search(scripts, mw, re_wsid)) wsid = mw[1].str();
            std::set<std::string> paths;
            for (auto it = std::sregex_iterator(scripts.begin(), scripts.end(), re_create);
                 it != std::sregex_iterator();
                 ++it)
                paths.insert((*it)[1].str());
            for (const auto& path : paths) {
                if (pool_jsons.size() >= kTotal) break;
                std::string resolved;
                std::vector<std::string> candidates { path };
                if (! wsid.empty()) {
                    const auto slash = path.find('/');
                    if (slash != std::string::npos)
                        candidates.push_back(path.substr(0, slash + 1) + "workshop/" + wsid + "/" +
                                             path.substr(slash + 1));
                }
                for (const auto& c : candidates)
                    if (vfs.Contains("/assets/" + c)) {
                        resolved = c;
                        break;
                    }
                if (resolved.empty()) continue;
                std::string base_name;
                GET_JSON_NAME_VALUE_NOWARN(obj, "name", base_name);
                for (usize k = 0; k < kPerPath && pool_jsons.size() < kTotal; k++) {
                    nlohmann::json clone = nlohmann::json::object();
                    for (const auto& key : { "origin", "scale", "angles", "size", "parallaxDepth",
                                             "alpha", "color", "brightness", "colorBlendMode",
                                             "alignment" }) {
                        if (! obj.contains(key)) continue;
                        const auto& v = obj.at(key);
                        clone[key] = v.is_object() && v.contains("value") ? v.at("value") : v;
                    }
                    clone["image"]   = resolved;
                    clone["id"]      = next_id--;
                    clone["name"]    = base_name + "\x01pool" + std::to_string(k);
                    clone["visible"] = false;
                    clone["__mural_pool"] = path;
                    pool_jsons.push_back(std::move(clone));
                }
            }
        }
    }
    std::vector<SceneObject> objects;
    objects.reserve(json_objects.size() + pool_jsons.size());
    std::vector<const nlohmann::json*> all_objects;
    for (const auto& obj : json_objects) all_objects.push_back(&obj);
    for (const auto& obj : pool_jsons) all_objects.push_back(&obj);
    for (const auto* pobj : all_objects) {
        const auto& obj = *pobj;
        auto& object = objects.emplace_back(obj);
        GET_JSON_NAME_VALUE_NOWARN(obj, "id", object.id);
        GET_JSON_NAME_VALUE_NOWARN(obj, "parent", object.parent_id);
        if (obj.contains("image") && ! obj.at("image").is_null()) {
            ParseObjectPayload<wpscene::WPImageObject>(object, vfs);
        } else if (obj.contains("particle") && ! obj.at("particle").is_null()) {
            ParseObjectPayload<wpscene::WPParticleObject>(object, vfs);
        } else if (obj.contains("sound") && ! obj.at("sound").is_null()) {
            ParseObjectPayload<wpscene::WPSoundObject>(object, vfs);
        } else if (obj.contains("light") && ! obj.at("light").is_null()) {
            ParseObjectPayload<wpscene::WPLightObject>(object, vfs);
        } else if (obj.contains("model") && obj.at("model").is_string()) {
            wpscene::WPModelObject model;
            if (model.FromJson(obj)) object.payload = std::move(model);
        }
    }

    if (sc.general.orthogonalprojection.auto_) {
        i32 w = 0, h = 0;
        for (auto& object : objects) {
            auto* img = std::get_if<wpscene::WPImageObject>(&object.payload);
            if (img == nullptr) continue;
            i32 size = (i32)(img->size.at(0) * img->size.at(1));
            if (size > w * h) {
                w = (i32)img->size.at(0);
                h = (i32)img->size.at(1);
            }
        }
        sc.general.orthogonalprojection.width  = w;
        sc.general.orthogonalprojection.height = h;
    }

    InitContext(context, vfs, sc);
    ParseCamera(context, sc.general);
    // Mural: a scene without an orthogonal projection is a 3D scene seen through a
    // perspective camera (scene.json "camera", or camera objects with paths).
    // (very old scenes have no "orthogonalprojection" at all; with models in them they're 3D)
    if (sc.general.isOrtho && json.contains("general") && ! json.at("general").contains("orthogonalprojection")) {
        for (const auto& o : json_objects)
            if (o.is_object() && o.contains("model") && o.at("model").is_string()) {
                sc.general.isOrtho = false;
                break;
            }
    }
    context.is3d = ! sc.general.isOrtho;
    g_mural_scene_depth = false;
    if (context.is3d && ! (std::getenv("MURAL_NO_SHADOWS") && std::string(std::getenv("MURAL_NO_SHADOWS")) == "1") &&
        ! std::getenv("MURAL_NO_SCENE_DEPTH")) {
        for (const auto& o : json_objects)
            if (o.is_object() && o.contains("particle") && o.at("particle").is_string()) {
                g_mural_scene_depth = true;
                break;
            }
    }
    // Mural: shadows from the first directional light that casts them
    if (context.is3d && ! (std::getenv("MURAL_NO_SHADOWS") && std::string(std::getenv("MURAL_NO_SHADOWS")) == "1")) {
        for (auto& object : objects) {
            const auto* light = std::get_if<wpscene::WPLightObject>(&object.payload);
            if (! light || ! object.json.contains("castshadow")) continue;
            const auto cast = userProps.ResolveValue(object.json.at("castshadow"));
            const bool on   = cast.is_boolean() ? cast.get<bool>()
                              : cast.is_object() && cast.contains("value") && cast.at("value").is_boolean()
                                  ? cast.at("value").get<bool>()
                                  : false;
            if (! on) continue;
            const std::string type = object.json.value("light", std::string());
            if ((type == "ldirectional" || type == "directional") && context.shadow_light_id == 0) {
                context.shadows         = true;
                context.shadow_light_id = object.id;
                for (int c = 0; c < 3; c++) {
                    const std::string key = "cascadedistance" + std::to_string(c);
                    if (object.json.contains(key) && object.json.at(key).is_number())
                        context.shadow_cascades[(usize)c] = std::max(0.1, object.json.at(key).get<double>());
                }
                for (int c = 1; c < 3; c++)
                    context.shadow_cascades[(usize)c] =
                        std::max(context.shadow_cascades[(usize)c], context.shadow_cascades[(usize)c - 1] * 1.5);
            } else if ((type == "lpoint" || type == "point" || type == "lspot" || type == "spot") &&
                       context.shadow_point_ids.size() < 2) {
                context.shadows = true;
                context.shadow_point_ids.push_back(object.id);
            }
        }
        if (context.shadows || g_mural_scene_depth) {
            auto cam = std::make_shared<SceneCamera>(2, 2, 0.01f, 100.0f);
            context.scene->cameras["mural_shadow"] = cam;
        }
    }
    if (context.is3d) {
        auto& scene = *context.scene;
        auto  cam   = std::make_shared<SceneCamera>(
            16.0f / 9.0f, sc.general.nearz, sc.general.farz, sc.general.fov);
        scene.cameras["scene3d"] = cam;
        context.global_base_uniforms["g_LightSkylightColor"] = sc.general.skylightcolor;
        context.shader_updater->Scene3D().SetSceneCamera(
            cam.get(),
            Vector3d(sc.camera.eye[0], sc.camera.eye[1], sc.camera.eye[2]),
            Vector3d(sc.camera.center[0], sc.camera.center[1], sc.camera.center[2]),
            Vector3d(sc.camera.up[0], sc.camera.up[1], sc.camera.up[2]),
            sc.general.fov);
        // Mural: older scenes keep their camera paths on the scene camera ("camera": {"paths":
        // ["scripts/camera_00.json"]}): keyframes of eye/center/up with timestamps, played over
        // each path's duration in seconds.
        if (json.contains("camera") && json.at("camera").is_object() &&
            json.at("camera").contains("paths") && json.at("camera").at("paths").is_array()) {
            WPScene3D::CameraObject camobj;
            auto holder = std::make_shared<SceneNode>();
            context.scene->sceneGraph->AppendChild(holder);
            camobj.node = holder.get();
            camobj.fov  = sc.general.fov;
            auto vec3   = [](const nlohmann::json& j, const char* k, std::array<double, 3> d) {
                if (! j.contains(k) || ! j.at(k).is_string()) return d;
                std::stringstream ss(j.at(k).get<std::string>());
                for (auto& x : d) ss >> x;
                return d;
            };
            for (const auto& jf : json.at("camera").at("paths")) {
                if (! jf.is_string()) continue;
                nlohmann::json jPaths;
                if (! PARSE_JSON(fs::GetFileContent(vfs, "/assets/" + jf.get<std::string>()), jPaths) ||
                    ! jPaths.contains("paths") || ! jPaths.at("paths").is_array())
                    continue;
                for (const auto& jp : jPaths.at("paths")) {
                    if (! jp.contains("transforms") || ! jp.at("transforms").is_array() ||
                        jp.at("transforms").empty())
                        continue;
                    const auto& tr       = jp.at("transforms");
                    double      last_ts  = 0;
                    for (const auto& t : tr) last_ts = std::max(last_ts, t.value("timestamp", 0.0));
                    double duration = jp.value("duration", last_ts);
                    if (duration <= 0) duration = std::max(last_ts, 5.0);
                    const double scale = last_ts > 0 ? duration / last_ts : 1.0;
                    WPScene3D::CameraPath cp;
                    cp.fps    = 30;
                    cp.length = duration * cp.fps;
                    for (const auto& t : tr) {
                        const double frame = t.value("timestamp", 0.0) * scale * cp.fps;
                        const auto   e = vec3(t, "eye", { 0, 0, 0 }), c = vec3(t, "center", { 0, 0, -1 }),
                                   u = vec3(t, "up", { 0, 1, 0 });
                        for (int i = 0; i < 3; i++) {
                            cp.eye[i].AddKey({ .frame = frame, .value = e[i] });
                            cp.center[i].AddKey({ .frame = frame, .value = c[i] });
                            cp.up[i].AddKey({ .frame = frame, .value = u[i] });
                        }
                    }
                    camobj.paths.push_back(std::move(cp));
                }
            }
            if (! camobj.paths.empty()) context.shader_updater->Scene3D().AddCamera(std::move(camobj));
        }
    }

    {
        context.scene->renderTargets[SpecTex_Default.data()] = {
            .width  = context.ortho_w,
            .height = context.ortho_w,
            .bind   = { .enable = true, .screen = true },
        };
        context.scene->renderTargets[WE_MIP_MAPPED_FRAME_BUFFER.data()] = {
            .width      = context.ortho_w,
            .height     = context.ortho_w,
            .has_mipmap = true,
            .bind       = { .enable = true, .name = SpecTex_Default.data() }
        };
        // Mural: planar reflections (older 3D scenes' "reflection" combo), at half size
        context.scene->renderTargets["_rt_Reflection"]      = { 2, 2, false };
        context.scene->renderTargets["_rt_Reflection"].bind = { .enable = true, .screen = true, .scale = 0.5 };
        // Mural: the shadow atlas (sun cascades on the left, cube faces on the right)
        context.scene->renderTargets[WE_SHADOW_ATLAS.data()] = {
            .width  = (context.shadows || g_mural_scene_depth) ? 4096 : 2048,
            .height = 2048,
        };
    }

    context.scene->scene_id        = scene_id;
    context.scene->user_props_json = userPropsOverride;

    WPShaderParser::InitGlslang();
    struct GlslangScope {
        ~GlslangScope() {
            WPShaderParser::FlushDeferred(false); // drops what an error left queued
            WPShaderParser::FinalGlslang();
        }
    } glslangScope;
    // Mural: new shaders compile together at the end, on every core
    WPShaderParser::BeginDeferred(&vfs);
    ClearSceneTextFonts();

    std::unordered_map<std::string, std::shared_ptr<std::atomic_bool>> soundLayers;
    std::unordered_map<const SceneObject*, std::shared_ptr<std::string>> text_targets;
    std::unordered_map<const SceneObject*, std::shared_ptr<float>>       pointsize_targets;
    std::vector<PendingText>                                             pending_texts;
    // Debugging aid: MURAL_SKIP_IDS="12,34" leaves those objects out
    std::unordered_set<i32> skip_ids;
    if (const char* env = std::getenv("MURAL_SKIP_IDS")) {
        std::stringstream ss(env);
        std::string       item;
        while (std::getline(ss, item, ','))
            if (! item.empty()) skip_ids.insert(std::atoi(item.c_str()));
    }
    for (auto& object : objects) {
        if (skip_ids.count(object.id)) continue;
        if (std::holds_alternative<std::monostate>(object.payload) &&
            object.json.contains("text")) {
            auto script = ParseTextScript(object.json.at("text"), userProps);
            bool layered = context.link_targets.count(object.id) > 0;
            if (object.json.contains("effects") && object.json.at("effects").is_array()) {
                for (const auto& e : object.json.at("effects")) {
                    bool v { true };
                    GET_JSON_NAME_VALUE_NOWARN(e, "visible", v);
                    layered |= v;
                }
            }
            if (script && layered) {
                object.node = MakeTransformNode(object);
                PendingText pt { &object, WPDynamicText {}, nullptr, std::move(*script), true };
                pending_texts.push_back(std::move(pt));
                continue;
            }
            if (! script) {
                // Mural: any other text (plain, or set by a scene script) is drawn as is; the
                // script host updates it each frame through the shared string.
                WPDynamicText dyn;
                const auto&   jt = object.json.at("text");
                if (jt.is_string()) *dyn.text = jt.get<std::string>();
                else if (jt.is_object() && jt.contains("value") && jt.at("value").is_string())
                    *dyn.text = jt.at("value").get<std::string>();
                dyn.glyphs = " !\"#$%&'()*+,./:;<=>?@[\\]^_`{|}~" + *dyn.text;
                text_targets[&object] = dyn.text;
                auto pointsize = std::make_shared<float>(0.0f);
                pointsize_targets[&object] = pointsize;
                // Drawn once the scripts have run: they decide the text, and so which
                // alphabets the glyph atlas needs (day names in Russian, for example).
                bool visible { true };
                GET_JSON_NAME_VALUE_NOWARN(object.json, "visible", visible);
                if (visible || layered) {
                    object.node = MakeTransformNode(object);
                    PendingText pt { &object, std::move(dyn), pointsize, std::nullopt, layered };
                    pending_texts.push_back(std::move(pt));
                }
                continue;
            }
            if (script) {
                auto  node     = MakeTransformNode(object);
                auto& textures = static_cast<WPTexImageParser&>(*context.scene->imageParser);
                if (auto update = AddSceneText(*node,
                                               object.json,
                                               std::move(*script),
                                               vfs,
                                               textures,
                                               context.text_shader)) {
                    WPShaderValueData data;
                    GET_JSON_NAME_VALUE_NOWARN(object.json, "parallaxDepth", data.parallaxDepth);
                    context.shader_updater->SetNodeData(node.get(), data);
                    context.shader_updater->AddTextUpdate(std::move(update));
                    object.node = std::move(node);
                }
            }
            continue;
        }
        object.node = std::visit(
            visitor::overload {
                [&](wpscene::WPImageObject& obj) {
                    auto node  = ParseImageObj(context, obj);
                    auto scale = object.json.find("scale");
                    if (node && scale != object.json.end()) {
                        if (auto script = ParseSpectrum16Script(*scale, userProps)) {
                            const float initial = obj.scale[0];
                            node->SetAnimatedScale(initial * script->minimum);
                            context.shader_updater->AddAudioUpdate(
                                [target = node.get(), initial, script = *script](
                                    const auto& average, float dt) mutable {
                                    target->SetAnimatedScale(initial * script.Update(average, dt));
                                });
                        }
                    }
                    return node;
                },
                [&](wpscene::WPParticleObject& obj) {
                    std::optional<WPSpectrum16Script> rateScript;
                    auto overrides = object.json.find("instanceoverride");
                    if (overrides != object.json.end() && overrides->is_object()) {
                        auto rate = overrides->find("rate");
                        if (rate != overrides->end())
                            rateScript = ParseSpectrum16Script(*rate, userProps);
                    }
                    return ParseParticleObj(context, obj, {}, rateScript);
                },
                [&](wpscene::WPSoundObject& obj) -> std::shared_ptr<SceneNode> {
                    soundLayers[obj.name] = WPSoundParser::Parse(obj, *context.vfs, sm);
                    return nullptr;
                },
                [&](wpscene::WPLightObject& obj) {
                    return ParseLightObj(context, obj);
                },
                [&](wpscene::WPModelObject& obj) {
                    return ParseModelObj(context, obj);
                },
                [](std::monostate) -> std::shared_ptr<SceneNode> {
                    return nullptr;
                },
            },
            object.payload);
    }
    if (context.is3d) {
        // Camera objects are plain transforms here (their paths are played every frame).
        for (auto& object : objects) {
            if (object.node || ! object.json.contains("camera")) continue;
            object.node = MakeTransformNode(object);
            bool visible { true };
            GET_JSON_NAME_VALUE_NOWARN(object.json, "visible", visible);
            object.node->SetVisible(visible);
        }
    }
    AttachObjectNodes(*context.scene->sceneGraph, objects);
    if (context.is3d) {
        auto& scene3d = context.shader_updater->Scene3D();
        std::unordered_map<i32, SceneObject*> by_id;
        for (auto& object : objects) by_id[object.id] = &object;
        for (auto& object : objects) {
            if (! object.node) continue;
            // models (and anything else) hanging from a bone of their parent model
            std::string attachment;
            GET_JSON_NAME_VALUE_NOWARN(object.json, "attachment", attachment);
            if (! attachment.empty()) {
                auto inst = context.model_instances.find(object.parent_id);
                if (inst != context.model_instances.end())
                    scene3d.AddAttachment(object.node.get(), inst->second, attachment);
            }
            // layers and particles of a 3D scene are seen through its camera
            const bool image    = std::holds_alternative<wpscene::WPImageObject>(object.payload);
            const bool particle = std::holds_alternative<wpscene::WPParticleObject>(object.payload);
            if ((image || particle) && object.node->Camera().empty() && object.node->Mesh()) {
                object.node->SetCamera("scene3d");
                object.node->SetDepth({ .test = true, .write = false });
            }
            if (particle) {
                for (auto& child : object.node->GetChildren()) {
                    if (child->Camera().empty() && child->Mesh()) {
                        child->SetCamera("scene3d");
                        child->SetDepth({ .test = true, .write = false });
                    }
                }
            }
            if (object.json.contains("camera") && object.json.at("camera").is_string()) {
                WPScene3D::CameraObject cam;
                cam.node = object.node.get();
                GET_JSON_NAME_VALUE_NOWARN(object.json, "fov", cam.fov);
                std::string queue;
                GET_JSON_NAME_VALUE_NOWARN(object.json, "queuemode", queue);
                cam.random = queue != "sequence" && queue != "sequential";
                std::string path;
                GET_JSON_NAME_VALUE_NOWARN(object.json, "path", path);
                nlohmann::json jPaths;
                if (! path.empty() &&
                    PARSE_JSON(fs::GetFileContent(vfs, "/assets/" + path), jPaths) &&
                    jPaths.contains("paths") && jPaths.at("paths").is_array()) {
                    for (const auto& jp : jPaths.at("paths")) {
                        if (jp.contains("visible") && jp.at("visible").is_boolean() &&
                            ! jp.at("visible").get<bool>())
                            continue;
                        WPScene3D::CameraPath cp;
                        auto curve3 = [&](const char* key, std::array<WPTimelineCurve, 3>& out) {
                            if (! jp.contains(key) || ! jp.at(key).is_object()) return;
                            for (int c = 0; c < 3; c++) {
                                const std::string ck = "c" + std::to_string(c);
                                if (jp.at(key).contains(ck)) out[c].FromJson(jp.at(key).at(ck));
                            }
                        };
                        curve3("eye", cp.eye);
                        curve3("center", cp.center);
                        curve3("up", cp.up);
                        if (jp.contains("fov")) cp.fov.FromJson(jp.at("fov"));
                        if (jp.contains("options") && jp.at("options").is_object()) {
                            const auto& o = jp.at("options");
                            cp.fps        = o.value("fps", 30.0);
                            cp.length     = o.value("length", 0.0);
                        }
                        if (cp.fps <= 0) cp.fps = 30;
                        if (! cp.eye[0].Empty()) cam.paths.push_back(std::move(cp));
                    }
                }
                scene3d.AddCamera(std::move(cam));
            }
        }
    }
    for (const auto& object : objects) {
        const auto* image = std::get_if<wpscene::WPImageObject>(&object.payload);
        if (! object.node || ! image || ! image->visible) continue;
        const auto visible = object.json.find("visible");
        if (visible == object.json.end()) continue;
        const auto script = ParseSoundClickScript(*visible);
        if (! script) continue;
        const auto sound = soundLayers.find(std::string(*script));
        if (sound != soundLayers.end()) {
            context.scene->soundClicks.push_back(
                { object.node.get(), image->size[0], image->size[1], sound->second });
        }
    }

    // Mural: planar reflections
    {
        const ParseContext::ReflectMesh* reflector = nullptr;
        for (const auto& rm : context.reflect_meshes)
            if (rm.reflector) reflector = &rm;
        if (reflector && context.is3d && context.scene->cameras.count("scene3d")) {
            reflector->node->UpdateTrans();
            const Vector4d p = reflector->node->ModelTrans() * Vector4d(0, reflector->mean_y, 0, 1);
            const auto&    s3 = *context.scene->cameras.at("scene3d");
            auto cam = std::make_shared<SceneCamera>((float)s3.Aspect(), (float)s3.NearClip(),
                                                     (float)s3.FarClip(), (float)s3.Fov());
            context.scene->cameras["mural_reflect"] = cam;
            context.shader_updater->Scene3D().SetReflection(cam.get(), p.y());
            usize count = 0;
            for (const auto& rm : context.reflect_meshes) {
                if (rm.reflector) continue;
                auto twin = std::make_shared<SceneNode>();
                auto mesh = std::make_shared<SceneMesh>();
                mesh->ChangeMeshDataFrom(*rm.mesh);
                SceneMaterial mat(*rm.material);
                mesh->AddMaterial(std::move(mat));
                twin->AddMesh(mesh);
                twin->SetCamera("mural_reflect");
                auto d = rm.depth;
                // mirrored: front faces turn around
                d.cull = d.cull == SceneNode::Cull::Back    ? SceneNode::Cull::Front
                         : d.cull == SceneNode::Cull::Front ? SceneNode::Cull::Back
                                                            : SceneNode::Cull::None;
                twin->SetDepth(d);
                twin->SetReflectionPass(true);
                twin->SetTransformParent(rm.node.get());
                context.shader_updater->SetNodeData(twin.get(), rm.data);
                context.shader_updater->Scene3D().BindMesh(twin.get(), rm.instance);
                context.scene->preNodes.emplace_back(twin, std::string("_rt_Reflection"));
                count++;
            }
            LOG_INFO("planar reflection at y=%.3f, %zu meshes", p.y(), count);
        }
    }
    if (context.shadows || g_mural_scene_depth) {
        auto& s3d = context.shader_updater->Scene3D();
        if (g_mural_scene_depth) s3d.SetSceneDepth(true);
        for (auto& object : objects) {
            if (! object.node) continue;
            const bool sun   = object.id == context.shadow_light_id;
            const bool point = std::find(context.shadow_point_ids.begin(), context.shadow_point_ids.end(),
                                         object.id) != context.shadow_point_ids.end();
            if (! sun && ! point) continue;
            for (auto& l : context.scene->lights) {
                if (l->node() != object.node.get()) continue;
                if (sun) s3d.AddShadowSun(l.get(), context.shadow_cascades);
                else s3d.AddShadowPoint(l.get());
            }
        }
        const int views = s3d.ShadowViewCount();
        usize     casters = 0;
        for (auto& [node, out] : context.scene->preNodes)
            if (node->ShadowCaster()) {
                node->SetInstances((u32)views);
                casters++;
            }
        LOG_INFO("shadows: sun %s (cascades %.1f %.1f %.1f), %zu point lights, %zu casters",
                 context.shadow_light_id ? "yes" : "no", context.shadow_cascades[0],
                 context.shadow_cascades[1], context.shadow_cascades[2], context.shadow_point_ids.size(),
                 casters);
    }
    SetupSceneScripts(context, objects, text_targets, pointsize_targets, userProps);
    for (auto& pending : pending_texts) CreatePendingText(context, vfs, pending);
    if (json.contains("general")) AddBloom(context, vfs, json.at("general"), userProps);
    WPShaderParser::FlushDeferred();

    return context.scene;
} catch (const nlohmann::json::exception& e) {
    LOG_ERROR("Invalid scene data: %s", e.what());
    return nullptr;
}
