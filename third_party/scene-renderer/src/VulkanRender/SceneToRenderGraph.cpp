#include <algorithm>
#include "SceneToRenderGraph.hpp"

#include "Scene/Scene.h"
#include "RenderGraph/RenderGraph.hpp"
#include "SpecTexs.hpp"
#include "Utils/Logging.h"
#include "Core/MapSet.hpp"

#include "VulkanRender/AllPasses.hpp"
#include "VulkanRender/PassCache.hpp"

using namespace wallpaper;
namespace wallpaper::rg
{

void doCopy(RenderGraphBuilder& builder, vulkan::CopyPass::Desc& desc, TexNode* in, TexNode* out,
            Scene& scene) {
    builder.read(in);
    builder.write(out);

    desc.src = in->key();
    desc.dst = out->key();
    vulkan::CountRealTargetWrite(scene.rt_write_count, desc.dst);
}
void addCopyPass(RenderGraph& rgraph, Scene& scene, TexNode* in, TexNode* out) {
    rgraph.addPass<vulkan::CopyPass>(
        "copy",
        PassNode::Type::Copy,
        [&in, &out, &scene](RenderGraphBuilder& builder, vulkan::CopyPass::Desc& desc) {
            doCopy(builder, desc, in, out, scene);
        });
}

void addCopyPass(RenderGraph& rgraph, Scene& scene, const TexNode::Desc& in,
                 const TexNode::Desc& out) {
    rgraph.addPass<vulkan::CopyPass>(
        "copy",
        PassNode::Type::Copy,
        [&in, &out, &scene](RenderGraphBuilder& builder, vulkan::CopyPass::Desc& desc) {
            auto* in_node  = builder.createTexNode(in);
            auto* out_node = builder.createTexNode(out, true);
            doCopy(builder, desc, in_node, out_node, scene);
        });
}

TexNode* addCopyPass(RenderGraph& rgraph, Scene& scene, TexNode* in,
                     TexNode::Desc* out_desc = nullptr) {
    TexNode* copy { nullptr };
    rgraph.addPass<vulkan::CopyPass>(
        "copy",
        PassNode::Type::Copy,
        [&copy, in, out_desc, &scene](RenderGraphBuilder& builder, vulkan::CopyPass::Desc& pdesc) {
            auto desc = out_desc == nullptr ? in->genDesc() : *out_desc;
            if (out_desc == nullptr) {
                desc.key += "_" + std::to_string(in->version()) + "_copy";
                desc.name += "_" + std::to_string(in->version()) + "_copy";
            }
            copy = builder.createTexNode(desc, true);
            doCopy(builder, pdesc, in, copy, scene);
        });
    return copy;
}

static TexNode::Desc createTexDesc(std::string path) {
    return TexNode::Desc { .name = path,
                           .key  = path,
                           .type = IsSpecTex(path) ? TexNode::TexType::Temp
                                                   : TexNode::TexType::Imported };
}
} // namespace wallpaper::rg

static void TraverseNode(const std::function<void(SceneNode*)>& func, SceneNode* node) {
    func(node);
    for (auto& child : node->GetChildren()) TraverseNode(func, child.get());
}

static void CheckAndSetSprite(Scene& scene, vulkan::CustomShaderPass::Desc& desc,
                              std::span<const std::string> texs) {
    for (usize i = 0; i < texs.size(); i++) {
        auto& tex = texs[i];
        if (! tex.empty() && ! IsSpecTex(tex) && scene.textures.count(tex) != 0) {
            const auto& stex = scene.textures.at(tex);
            if (stex.isSprite) {
                desc.sprites_map[i] = stex.spriteAnim;
            }
        }
    }
}

struct DelayLinkInfo {
    rg::NodeID id;
    rg::NodeID link_id;
    i32        tex_index;
};

struct ExtraInfo {
    Map<size_t, rg::TexNode*>  id_link_map {};
    Map<SceneNode*, i32>       link_nodes {};     // Mural: pass whose output is a layer's link tex
    Set<size_t>                local_link_ids {}; // layers linked from their own layer-space pass
    std::vector<DelayLinkInfo> link_info {};
    rg::RenderGraph*           rgraph { nullptr };
    Scene*                     scene { nullptr };
    bool                       use_mipmap_framebuffer { false };
    Set<std::string>           depth_started {}; // Mural: targets whose depth buffer is cleared
};

static void ToGraphPass(SceneNode* node, std::string_view output, i32 imgId, ExtraInfo& extra) {
    auto& rgraph = *extra.rgraph;
    auto& scene  = *extra.scene;

    auto loadEffect = [node, &rgraph, &scene, &extra](SceneImageEffectLayer* effs) {
        effs->ResolveEffect(scene.default_effect_mesh, "effect");

        for (usize i = 0; i < effs->EffectCount(); i++) {
            auto& eff     = effs->GetEffect(i);
            auto  cmdItor = eff->commands.begin();
            auto  cmdEnd  = eff->commands.end();
            int   nodePos = 0;
            for (auto& n : eff->nodes) {
                if (cmdItor != cmdEnd && nodePos == cmdItor->afterpos) {
                    // both copy and swap use copy pass;
                    // true swap would need temp FBO support in render graph
                    rg::addCopyPass(rgraph,
                                    scene,
                                    rg::createTexDesc(cmdItor->src),
                                    rg::createTexDesc(cmdItor->dst));
                    cmdItor++;
                }
                auto& name = n.output;
                ToGraphPass(n.sceneNode.get(), name, node->ID(), extra);
                nodePos++;
            }
        }
    };

    if (node->Mesh() == nullptr) return;
    auto* mesh = node->Mesh();
    if (mesh->Material() == nullptr) return;
    auto* material   = mesh->Material();
    auto* mshaderPtr = material->customShader.shader.get();

    SceneImageEffectLayer* imgeff = nullptr;
    if (! node->Camera().empty()) {
        if (! scene.cameras.count(node->Camera())) {
            LOG_ERROR("camera \"%s\" missing, layer not drawn", node->Camera().c_str());
            return;
        }
        auto& cam = scene.cameras.at(node->Camera());
        if (cam->HasImgEffect()) {
            imgeff = cam->GetImgEffect().get();
            output = imgeff->FirstTarget();
        }
    }

    if (imgeff != nullptr && imgeff->IsLinkSource()) {
        imgeff->ResolveEffect(scene.default_effect_mesh, "effect");
        if (imgeff->LinkNode() != nullptr) extra.link_nodes[imgeff->LinkNode()] = imgId;
    }

    // Invisible nodes without effects render to an offscreen RT so they don't
    // composite into the main scene but remain accessible via id_link_map.
    std::string offscreen_output;
    if (imgeff == nullptr && node->IsOffscreen()) {
        offscreen_output = GenOffscreenRT(imgId);
        output           = offscreen_output;
    }

    std::string passName = material->name;

    rgraph.addPass<vulkan::CustomShaderPass>(
        passName,
        rg::PassNode::Type::CustomShader,
        [material, node, &output, &imgId, &rgraph, &scene, &extra](
            rg::RenderGraphBuilder& builder, vulkan::CustomShaderPass::Desc& pdesc) {
            const auto& pass = builder.workPassNode();
            pdesc.node       = node;
            pdesc.output     = output;
            if (node->Uses3D()) {
                pdesc.clear_depth = ! exists(extra.depth_started, std::string(output));
                extra.depth_started.insert(std::string(output));
            }
            vulkan::CountRealTargetWrite(scene.rt_write_count, pdesc.output);
            CheckAndSetSprite(scene, pdesc, material->textures);
            for (usize i = 0; i < material->textures.size(); i++) {
                const auto&  url = material->textures[i];
                rg::TexNode* input { nullptr };
                if (url.empty()) {
                    pdesc.textures.emplace_back("");
                    continue;
                } else if (IsSpecLinkTex(url)) {
                    auto id = ParseLinkTex(url);
                    extra.link_info.push_back(
                        DelayLinkInfo { .id = pass.ID(), .link_id = id, .tex_index = (i32)i });
                    pdesc.textures.emplace_back("");
                    continue;
                } else {
                    rg::TexNode::Desc desc;
                    desc.key  = url;
                    desc.name = url;
                    desc.type = ! IsSpecTex(url) ? rg::TexNode::TexType::Imported
                                                 : rg::TexNode::TexType::Temp;
                    input     = builder.createTexNode(desc);
                    if (IsSpecTex(url)) builder.markVirtualWrite(input);
                    if (sstart_with(url, WE_MIP_MAPPED_FRAME_BUFFER))
                        extra.use_mipmap_framebuffer = true;
                }

                if (url == output) {
                    builder.markSelfWrite(input);
                    input = rg::addCopyPass(rgraph, scene, input);
                }
                builder.read(input);
                pdesc.textures.emplace_back(input->key());
            }

            rg::TexNode* output_node { nullptr };
            output_node =
                builder.createTexNode(rg::TexNode::Desc { .name = output.data(),
                                                          .key  = output.data(),
                                                          .type = rg::TexNode::TexType::Temp },
                                      true);
            builder.write(output_node);
            if (auto link = extra.link_nodes.find(node); link != extra.link_nodes.end()) {
                extra.id_link_map[(usize)link->second] = output_node;
                extra.local_link_ids.insert((usize)link->second);
            } else if (output == GenOffscreenRT(imgId) &&
                       ! exists(extra.local_link_ids, (usize)imgId)) {
                // Mural: only layer-space results can be linked. A pass drawing straight onto
                // the screen is not the layer's own image (that used to hand linking layers a
                // copy of the whole screen).
                extra.id_link_map[(usize)imgId] = output_node;
            }
        });

    // load effect
    if (imgeff != nullptr) loadEffect(imgeff);
}

std::unique_ptr<rg::RenderGraph> wallpaper::sceneToRenderGraph(Scene& scene) {
    scene.rt_write_count.clear();
    std::unique_ptr<rg::RenderGraph> rgraph = std::make_unique<rg::RenderGraph>();
    ExtraInfo                        extra { .rgraph = rgraph.get(), .scene = &scene };
    for (auto& [node, output] : scene.preNodes) ToGraphPass(node.get(), output, node->ID(), extra);
    std::vector<SceneNode*> order;
    TraverseNode([&order](SceneNode* node) { order.push_back(node); }, scene.sceneGraph.get());
    // Mural: in a run of 3D model draws, opaque ones go first and see-through ones after them,
    // farthest first (Wallpaper Engine's transparent sorting), so a see-through mesh drawn early
    // doesn't hide what's behind it.
    {
        Eigen::Vector3d eye(0, 0, 0);
        if (auto it = scene.cameras.find("scene3d"); it != scene.cameras.end() && it->second->UsesLookAt())
            eye = it->second->Eye();
        auto is3d = [](SceneNode* n) {
            return n->Camera() == "scene3d" && n->Mesh() && n->Mesh()->Material();
        };
        auto see_through = [](SceneNode* n) {
            return n->Mesh()->Material()->blenmode != BlendMode::Normal;
        };
        for (usize i = 0; i < order.size();) {
            if (! is3d(order[i])) {
                i++;
                continue;
            }
            usize j = i;
            while (j < order.size() && (is3d(order[j]) || ! order[j]->Mesh())) j++;
            auto dist = [&eye](SceneNode* n) {
                n->UpdateTrans();
                const Eigen::Vector3d p = n->ModelTrans().block<3, 1>(0, 3);
                return (p - eye).squaredNorm();
            };
            std::stable_partition(order.begin() + (std::ptrdiff_t)i, order.begin() + (std::ptrdiff_t)j,
                                  [&](SceneNode* n) { return ! n->Mesh() || ! see_through(n); });
            auto first_tr = std::find_if(order.begin() + (std::ptrdiff_t)i, order.begin() + (std::ptrdiff_t)j,
                                         [&](SceneNode* n) { return n->Mesh() && see_through(n); });
            std::stable_sort(first_tr, order.begin() + (std::ptrdiff_t)j,
                             [&](SceneNode* a, SceneNode* b) { return dist(a) > dist(b); });
            i = j;
        }
    }
    for (auto* node : order) ToGraphPass(node, SpecTex_Default, node->ID(), extra);
    for (auto& [node, output] : scene.postNodes) ToGraphPass(node.get(), output, node->ID(), extra);

    for (auto& info : extra.link_info) {
        if (! exists(extra.id_link_map, info.link_id)) {
            LOG_ERROR("link tex %d not found", info.link_id);
            continue;
        }
        rgraph->afterBuild(
            info.id, [&rgraph, &extra, &info](rg::RenderGraphBuilder& builder, rg::Pass& rgpass) {
                auto& pass = static_cast<vulkan::CustomShaderPass&>(rgpass);

                auto* link_tex_node = extra.id_link_map.at(info.link_id);
                auto  copy_desc     = link_tex_node->genDesc();
                copy_desc.key       = GenLinkTex((idx)info.link_id);
                copy_desc.name      = copy_desc.key;

                auto new_in = rg::addCopyPass(*rgraph, *extra.scene, link_tex_node, &copy_desc);
                builder.read(new_in);
                pass.setDescTex((u32)info.tex_index, new_in->key());
                return true;
            });
    }

    if (extra.use_mipmap_framebuffer) {
        rg::addCopyPass(*rgraph,
                        scene,
                        rg::TexNode::Desc { .name = SpecTex_Default.data(),
                                            .key  = SpecTex_Default.data(),
                                            .type = rg::TexNode::TexType::Temp },
                        rg::TexNode::Desc { .name = WE_MIP_MAPPED_FRAME_BUFFER.data(),
                                            .key  = WE_MIP_MAPPED_FRAME_BUFFER.data(),
                                            .type = rg::TexNode::TexType::Temp });
    }

    return rgraph;
}
