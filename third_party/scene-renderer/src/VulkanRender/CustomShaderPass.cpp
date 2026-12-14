#include "CustomShaderPass.hpp"
#include "Scene/Scene.h"
#include "Scene/SceneShader.h"

#include "SpecTexs.hpp"
#include "Vulkan/Shader.hpp"
#include "Utils/Logging.h"
#include "Utils/AutoDeletor.hpp"
#include "Resource.hpp"
#include "VideoTexture.hpp"
#include "Fs/VFS.h"
#include "Image.hpp"
#include <mutex>
#include "PassCommon.hpp"
#include "PassCache.hpp"
#include "Interface/IImageParser.h"

#include "Core/ArrayHelper.hpp"

#include <cassert>

using namespace wallpaper::vulkan;

CustomShaderPass::CustomShaderPass(const Desc& desc) {
    m_desc.node        = desc.node;
    m_desc.textures    = desc.textures;
    m_desc.output      = desc.output;
    m_desc.sprites_map = desc.sprites_map;
};
CustomShaderPass::~CustomShaderPass() {}

std::optional<vvk::RenderPass> CreateRenderPass(const vvk::Device& device, VkFormat format,
                                                VkAttachmentLoadOp loadOp,
                                                VkImageLayout      finalLayout,
                                                int                depth = 0) {
    // depth: 0 none, 1 load the shared depth buffer, 2 clear it
    VkAttachmentDescription attachment {
        .format         = format,
        .samples        = VK_SAMPLE_COUNT_1_BIT,
        .loadOp         = loadOp, // VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp        = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout    = finalLayout, // ShaderReadOnlyOptimal
    };

    if (loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) {
        attachment.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    VkAttachmentReference attachment_ref {
        .attachment = 0,
        .layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };

    VkAttachmentDescription depth_attachment {
        .format         = VK_FORMAT_D32_SFLOAT,
        .samples        = VK_SAMPLE_COUNT_1_BIT,
        .loadOp         = depth == 2 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp        = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout  = depth == 2 ? VK_IMAGE_LAYOUT_UNDEFINED
                                     : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference depth_ref {
        .attachment = 1,
        .layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };

    VkSubpassDescription subpass {
        .pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount    = 1,
        .pColorAttachments       = &attachment_ref,
        .pDepthStencilAttachment = depth ? &depth_ref : nullptr,
    };

    // Earlier passes may have written this attachment (colour output or a copy)
    // or sampled it; wait for those writes, not just for fragment shading, or the
    // GPU can overlap the passes tile by tile (write-after-write on the canvas).
    VkSubpassDependency dependency {
        .srcSubpass    = VK_SUBPASS_EXTERNAL,
        .dstSubpass    = 0,
        .srcStageMask  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };

    if (depth) {
        dependency.srcStageMask |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependency.dstStageMask |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependency.srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependency.dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    const std::array<VkAttachmentDescription, 2> attachments { attachment, depth_attachment };

    VkRenderPassCreateInfo creatinfo {
        .sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = depth ? 2u : 1u,
        .pAttachments    = attachments.data(),
        .subpassCount    = 1,
        .pSubpasses      = &subpass,
        .dependencyCount = 1,
        .pDependencies   = &dependency,
    };
    vvk::RenderPass pass;
    if (auto res = device.CreateRenderPass(creatinfo, pass); res == VK_SUCCESS) {
        return pass;
    } else {
        VVK_CHECK(res);
        return std::nullopt;
    }
}

static void UpdateUniform(StagingBuffer* buf, const StagingBufferRef& bufref,
                          const ShaderReflected::Block& block, std::string_view name,
                          const wallpaper::ShaderValue& value) {
    using namespace wallpaper;
    std::span<uint8_t> value_u8 { (uint8_t*)value.data(),
                                  value.size() * sizeof(ShaderValue::value_type) };
    auto               uni = block.member_map.find(name);
    if (uni == block.member_map.end()) {
        // log
        return;
    }

    size_t       offset = uni->second.offset;
    const size_t stride = uni->second.scalar_array_stride;
    if (stride > sizeof(float)) {
        if (value.size() > uni->second.num) return;
        for (size_t i = 0; i < value.size(); ++i)
            buf->writeToBuf(
                bufref, value_u8.subspan(i * sizeof(float), sizeof(float)), offset + i * stride);
        return;
    }
    size_t type_size = sizeof(float) * uni->second.num;
    if (type_size != value_u8.size()) {
        // assert(type_size == value_u8.size());
        ; // to do
    }
    buf->writeToBuf(bufref, value_u8, offset);
}

void CustomShaderPass::prepare(Scene& scene, const Device& device, RenderingResources& rr) {
    m_samples_video = false;
    m_desc.vk_textures.resize(m_desc.textures.size());
    for (usize i = 0; i < m_desc.textures.size(); i++) {
        auto& tex_name = m_desc.textures[i];
        if (tex_name.empty()) continue;

        ImageSlotsRef img_slots;
        if (IsSpecTex(tex_name)) {
            if (scene.renderTargets.count(tex_name) == 0) continue;
            auto& rt  = scene.renderTargets.at(tex_name);
            auto  opt = rr.rt_pool->Query(tex_name, ToTexKey(rt), ! rt.allowReuse);
            if (! opt.has_value()) continue;
            img_slots.slots = { opt.value() };
        } else {
            auto image = scene.imageParser->Parse(tex_name);
            if (image && image->header.video && rr.videos != nullptr && scene.vfs) {
                // Video texture: sample the decoded frames. The pass then
                // changes every frame and must never be cached as static.
                if (auto* live = rr.videos->Acquire(
                        tex_name, *scene.vfs, *image->header.video, image->header.sample)) {
                    img_slots       = *live;
                    m_samples_video = true;
                }
            }
            if (image && image->header.media && rr.videos != nullptr) {
                // album art: replaced while the scene runs, so never cached as static
                if (auto* live = rr.videos->AcquireMedia(image->header.media, image->header.sample)) {
                    img_slots       = *live;
                    m_samples_video = true;
                }
            }
            if (image && img_slots.slots.empty()) {
                img_slots =
                    device.asset_cache().CreateTexShared(*image, rr.screen_token, scene.scene_id);
            } else if (! image) {
                LOG_ERROR("parse tex \"%s\" failed", tex_name.c_str());
            }
        }
        m_desc.vk_textures[i] = img_slots;
    }
    SceneMesh& mesh   = *(m_desc.node->Mesh());
    m_desc.dyn_vertex = mesh.Dynamic();

    std::vector<Uni_ShaderSpv> spvs;
    DescriptorSetInfo          descriptor_info;
    ShaderReflected            ref;
    {
        SceneShader& shader = *(mesh.Material()->customShader.shader);

        if (! GenReflect(shader.codes, spvs, ref)) {
            LOG_ERROR("gen spv reflect failed, %s", shader.name.c_str());
            return;
        }

        // Whether the shader reads any per-frame-varying uniform; such a pass must
        // not be cached as frame-static. Covers time, cursor/parallax, and puppet
        // bones (driven by frameTime). Check every uniform block, not just the first.
        for (auto& block : ref.blocks) {
            const bool usesSpectrum = std::any_of(WE_AUDIO_SPECTRUM_NAMES.begin(),
                                                  WE_AUDIO_SPECTRUM_NAMES.end(),
                                                  [&](const auto& names) {
                                                      return exists(block.member_map, names[0]) ||
                                                             exists(block.member_map, names[1]);
                                                  });
            if (exists(block.member_map, G_TIME) || exists(block.member_map, G_DAYTIME) ||
                exists(block.member_map, G_POINTERPOSITION) ||
                exists(block.member_map, G_PARALLAXPOSITION) || exists(block.member_map, G_BONES) ||
                usesSpectrum) {
                m_uses_time_uniforms = true;
                break;
            }
        }

        auto& bindings = descriptor_info.bindings;
        bindings.resize(ref.binding_map.size());

        /*
        LOG_INFO("----shader------");
        LOG_INFO("%s", shader.name.c_str());
        LOG_INFO("--inputs:");
        for (auto& i : ref.input_location_map) {
            LOG_INFO("%d %s", i.second, i.first.c_str());
        }
        LOG_INFO("--bindings:");
        */

        std::transform(
            ref.binding_map.begin(), ref.binding_map.end(), bindings.begin(), [](auto& item) {
                // LOG_INFO("%d %s", item.second.binding, item.first.c_str());
                return item.second;
            });

        for (usize i = 0; i < m_desc.vk_textures.size(); i++) {
            i32 binding { -1 };
            if (exists(ref.binding_map, WE_GLTEX_NAMES[i]))
                binding = (i32)ref.binding_map.at(WE_GLTEX_NAMES[i]).binding;
            if (binding >= 0 && m_desc.vk_textures[i].slots.empty()) {
                // Mural: Windows samples a missing texture as transparent black and still
                // draws the pass. Skipping it instead left the layer's buffer undefined,
                // which made whole layers vanish (or show garbage).
                LOG_INFO("texture %zu (\"%s\") of '%s' unavailable; using transparent",
                         i,
                         m_desc.textures[i].c_str(),
                         mesh.Material()->customShader.shader->name.c_str());
                static Image     transparent;
                static std::once_flag made;
                std::call_once(made, [] {
                    auto& img         = transparent;
                    img.key           = "__mural_transparent";
                    img.header.width  = img.header.height = 1;
                    img.header.mapWidth = img.header.mapHeight = 1;
                    img.header.format = TextureFormat::RGBA8;
                    img.header.count  = 1;
                    Image::Slot slot;
                    slot.width = slot.height = 1;
                    ImageData mip;
                    mip.width = mip.height = 1;
                    mip.size               = 4;
                    mip.data = ImageDataPtr(new uint8_t[4] { 0, 0, 0, 0 }, [](uint8_t* p) {
                        delete[] p;
                    });
                    slot.mipmaps.push_back(std::move(mip));
                    img.slots.push_back(std::move(slot));
                });
                m_desc.vk_textures[i] =
                    device.asset_cache().CreateTexShared(transparent, rr.screen_token, "mural");
                if (m_desc.vk_textures[i].slots.empty()) {
                    LOG_ERROR("required texture \"%s\" is unavailable; skipping pass",
                              m_desc.textures[i].c_str());
                    return;
                }
            }
            m_desc.vk_tex_binding.push_back(binding);
        }
    }

    // Static-pass caching: a pass may be executed once and skipped afterwards
    // when its output never changes. That holds when the pass is static (no
    // dynamic geometry/sprites), independent of time/pointer uniforms, reads
    // only frame-static inputs, writes a dedicated reusable effect buffer
    // (not the shared canvas, which PrePass clears every frame), and is the
    // only writer of that buffer. prepare() runs in topological order, so
    // input producers are recorded before consumers. A second writer of the
    // same name (effect ping-pong copy, later composite) overwrites the one
    // GPU image; skipping the producer then leaves the base layer black.
    {
        bool inputs_static = ! m_samples_video;
        for (auto& in_name : m_desc.textures) {
            if (in_name.empty()) continue;
            if (IsSpecTex(in_name)) {
                auto it = scene.rt_frame_static.find(in_name);
                if (it == scene.rt_frame_static.end() || ! it->second) {
                    inputs_static = false;
                    break;
                }
            }
        }
        auto&     out_rt  = scene.renderTargets.at(m_desc.output);
        const int writers = RealTargetWriteCount(scene.rt_write_count, m_desc.output);
        m_frame_static    = PassOutputFrameStatic(scene.cache_passes,
                                                  isStatic() && ! m_desc.node->AnimatedTransform(),
                                                  m_uses_time_uniforms,
                                                  inputs_static,
                                                  out_rt.allowReuse,
                                                  writers);
        scene.rt_frame_static[m_desc.output] = m_frame_static;
    }

    {
        auto& tex_name = m_desc.output;
        assert(IsSpecTex(tex_name));
        assert(scene.renderTargets.count(tex_name) > 0);
        auto& rt = scene.renderTargets.at(tex_name);
        // pin the output when caching so the pooled texture is never recycled
        // and keeps holding the cached result (in SHADER_READ_ONLY) across frames
        bool persist = m_frame_static || ! rt.allowReuse;
        if (auto opt = rr.rt_pool->Query(tex_name, ToTexKey(rt), persist); opt.has_value()) {
            m_desc.vk_output = opt.value();
        } else
            return;
    }

    m_desc.draw_count = 0;
    std::vector<VkVertexInputBindingDescription>   bind_descriptions;
    std::vector<VkVertexInputAttributeDescription> attr_descriptions;
    {
        m_desc.dyn_vertex = mesh.Dynamic();
        m_desc.vertex_bufs.resize(mesh.VertexCount());

        for (uint i = 0; i < mesh.VertexCount(); i++) {
            const auto& vertex    = mesh.GetVertexArray(i);
            auto        attrs_map = vertex.GetAttrOffsetMap();

            VkVertexInputBindingDescription bind_desc {
                .binding   = i,
                .stride    = (uint32_t)vertex.OneSizeOf(),
                .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
            };
            bind_descriptions.push_back(bind_desc);

            for (auto& item : ref.input_location_map) {
                auto& name   = item.first;
                auto& input  = item.second;
                usize offset = exists(attrs_map, name) ? attrs_map[name].offset : 0;
                // Mural: a mesh with a uv + lightmap uv pair also serves plain a_TexCoord
                if (! exists(attrs_map, name) && name == "a_TexCoord" && exists(attrs_map, std::string("a_TexCoordVec4")))
                    offset = attrs_map["a_TexCoordVec4"].offset;
                else if (! exists(attrs_map, name) && name == "a_TexCoordVec4" && exists(attrs_map, std::string("a_TexCoord")))
                    offset = attrs_map["a_TexCoord"].offset;

                VkVertexInputAttributeDescription attr_desc {
                    .location = input.location,
                    .binding  = i,
                    .format   = input.format,
                    .offset   = (u32)offset,
                };
                attr_descriptions.push_back(attr_desc);
            }
            {
                auto& buf = m_desc.vertex_bufs[i];
                if (! m_desc.dyn_vertex) {
                    if (! acquireStatic(rr, vertex.Data(), vertex.CapacitySizeOf(), buf)) return;
                } else {
                    if (! rr.dyn_buf->allocateSubRef(vertex.CapacitySizeOf(), buf)) return;
                }
            }
            m_desc.draw_count += (u32)(vertex.DataSize() / vertex.OneSize());
        }

        if (mesh.IndexCount() > 0) {
            auto&  indice     = mesh.GetIndexArray(0);
            size_t count      = (indice.DataCount() * 2) / 3;
            m_desc.draw_count = (u32)count * 3;
            auto& buf         = m_desc.index_buf;
            if (! m_desc.dyn_vertex) {
                if (! acquireStatic(rr, indice.Data(), indice.CapacitySizeof(), buf)) return;
            } else {
                if (! rr.dyn_buf->allocateSubRef(indice.CapacitySizeof(), buf)) return;
            }
        }
        // New staging allocations need the current mesh even if its vertices have not changed.
        if (m_desc.dyn_vertex) mesh.SetDirty();
    }
    {
        VkPipelineColorBlendAttachmentState color_blend;
        VkAttachmentLoadOp                  loadOp { VK_ATTACHMENT_LOAD_OP_DONT_CARE };
        {
            VkColorComponentFlags colorMask =
                VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
            bool alpha = ! (m_desc.node->Camera().empty() ||
                            sstart_with(m_desc.node->Camera(), "global") ||
                            m_desc.node->Camera() == "scene3d");

            if (alpha) colorMask |= VK_COLOR_COMPONENT_A_BIT;
            color_blend.colorWriteMask = colorMask;

            auto blendmode = mesh.Material()->blenmode;
            SetBlend(blendmode, color_blend);
            m_desc.blending = color_blend.blendEnable;

            SetAttachmentLoadOp(blendmode, loadOp);
            // a 3D draw covers only part of the target
            if (m_desc.node->Uses3D()) loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            if (m_desc.node->ShadowCaster()) {
                // packed depth: written as is
                color_blend.blendEnable = false;
                color_blend.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
                m_desc.blending = false;
            }
            if (m_desc.node->ClearsOutput()) {
                // text into its own buffer: one colour, so keep it straight (not darkened by
                // its own coverage) and let the coverage of overlapping glyphs add up
                loadOp                      = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color_blend.blendEnable     = true;
                color_blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                color_blend.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                color_blend.colorBlendOp        = VK_BLEND_OP_ADD;
                color_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                color_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                color_blend.alphaBlendOp        = VK_BLEND_OP_MAX;
                color_blend.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
                m_desc.blending = true;
            }
        }
        m_desc.use_depth = m_desc.node->Uses3D();
        if (m_desc.use_depth) {
            auto depth = rr.rt_pool->QueryDepth(m_desc.vk_output.extent.width,
                                                m_desc.vk_output.extent.height);
            if (depth) m_desc.vk_depth = *depth;
            else m_desc.use_depth = false;
        }
        auto opt = CreateRenderPass(device.handle(),
                                    VK_FORMAT_R8G8B8A8_UNORM,
                                    loadOp,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                    m_desc.use_depth ? 1 : 0);
        if (! opt.has_value()) return;
        auto& pass = opt.value();
        if (m_desc.use_depth) {
            // Whichever 3D draw runs first in a frame clears the depth buffer (draws of
            // hidden or broken layers may not run at all).
            auto clear_opt = CreateRenderPass(device.handle(),
                                              VK_FORMAT_R8G8B8A8_UNORM,
                                              (m_desc.node->ShadowCaster() || m_desc.node->ReflectionPass())
                                                  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                  : loadOp,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                              2);
            if (! clear_opt.has_value()) return;
            m_desc.depth_clear_pass = std::move(clear_opt.value());
            m_desc.depth_cleared    = rr.rt_pool->DepthClearMark(m_desc.vk_depth.extent.width,
                                                              m_desc.vk_depth.extent.height);
        }

        descriptor_info.push_descriptor = true;
        GraphicsPipeline pipeline;
        pipeline.toDefault();
        pipeline.addDescriptorSetInfo(spanone { descriptor_info })
            .setColorBlendStates(spanone { color_blend })
            .setTopology(m_desc.index_buf ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                                          : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .addInputBindingDescription(bind_descriptions)
            .addInputAttributeDescription(attr_descriptions);
        for (auto& spv : spvs) pipeline.addStage(std::move(spv));
        if (m_desc.use_depth) {
            const auto& d                   = m_desc.node->Depth();
            pipeline.depth.depthTestEnable  = d.test;
            pipeline.depth.depthWriteEnable = d.write;
            pipeline.depth.depthCompareOp   = VK_COMPARE_OP_LESS_OR_EQUAL;
            pipeline.depth.minDepthBounds   = 0.0f;
            pipeline.depth.maxDepthBounds   = 1.0f;
            pipeline.raster.cullMode = d.cull == SceneNode::Cull::Back    ? VK_CULL_MODE_BACK_BIT
                                       : d.cull == SceneNode::Cull::Front ? VK_CULL_MODE_FRONT_BIT
                                                                          : VK_CULL_MODE_NONE;
        }

        if (! pipeline.create(device, pass, m_desc.pipeline)) return;
    }

    {
        const std::array<VkImageView, 2> views { m_desc.vk_output.view, m_desc.vk_depth.view };
        VkFramebufferCreateInfo          info {
                     .sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                     .pNext           = nullptr,
                     .renderPass      = *m_desc.pipeline.pass,
                     .attachmentCount = m_desc.use_depth ? 2u : 1u,
                     .pAttachments    = views.data(),
            .width           = m_desc.vk_output.extent.width,
            .height          = m_desc.vk_output.extent.height,
            .layers          = 1,
        };
        VVK_CHECK_VOID_RE(device.handle().CreateFramebuffer(info, m_desc.fb));
    }

    if (! ref.blocks.empty()) {
        auto& block = ref.blocks.front();
        rr.dyn_buf->allocateSubRef(
            block.size, m_desc.ubo_buf, device.limits().minUniformBufferOffsetAlignment);
    }

    if (! ref.blocks.empty()) {
        std::function<void()> update_dyn_buf_op;
        if (m_desc.dyn_vertex) {
            auto& mesh        = *m_desc.node->Mesh();
            auto* dyn_buf     = rr.dyn_buf;
            auto& vertex_bufs = m_desc.vertex_bufs;
            auto& draw_count  = m_desc.draw_count;
            auto& index_buf   = m_desc.index_buf;
            update_dyn_buf_op = [&mesh, &vertex_bufs, &draw_count, &index_buf, dyn_buf]() {
                if (mesh.Dirty().exchange(false)) {
                    for (usize i = 0; i < mesh.VertexCount(); i++) {
                        const auto& vertex = mesh.GetVertexArray(i);
                        auto&       buf    = vertex_bufs[i];
                        if (! dyn_buf->writeToBuf(buf,
                                                  { (uint8_t*)vertex.Data(), vertex.DataSizeOf() }))
                            return;
                    }
                    if (mesh.IndexCount() > 0) {
                        auto& indice = mesh.GetIndexArray(0);
                        u32   count  = (u32)((indice.RenderDataCount() * 2) / 3);
                        draw_count   = count * 3;
                        auto& buf    = index_buf;
                        if (! dyn_buf->writeToBuf(buf,
                                                  { (uint8_t*)indice.Data(), indice.DataSizeOf() }))
                            return;
                    }
                }
            };
        }

        auto  block  = ref.blocks.front();
        auto* buf    = rr.dyn_buf;
        auto* bufref = &m_desc.ubo_buf;

        auto* node           = m_desc.node;
        auto* shader_updater = scene.shaderValueUpdater.get();
        auto& sprites        = m_desc.sprites_map;
        auto& vk_textures    = m_desc.vk_textures;

        m_desc.update_op = [shader_updater,
                            block,
                            buf,
                            bufref,
                            node,
                            &sprites,
                            &vk_textures,
                            update_dyn_buf_op]() {
            auto update_unf_op = [&block, buf, bufref](std::string_view       name,
                                                       wallpaper::ShaderValue value) {
                UpdateUniform(buf, *bufref, block, name, value);
            };
            shader_updater->UpdateUniforms(node, sprites, update_unf_op);
            // update image slot for sprites
            {
                for (auto& [i, sp] : sprites) {
                    if (i >= vk_textures.size()) continue;
                    vk_textures.at(i).active = sp.GetCurFrame().imageId;
                }
            }
            if (update_dyn_buf_op) update_dyn_buf_op();
        };

        auto exists_unf_op = [&block](std::string_view name) {
            return exists(block.member_map, name);
        };
        shader_updater->InitUniforms(node, exists_unf_op);

        // memset uniform buf
        buf->fillBuf(*bufref, 0, bufref->size, 0);
        {
            auto&      default_values = mesh.Material()->customShader.shader->default_uniforms;
            auto&      const_values   = mesh.Material()->customShader.constValues;
            std::array values_array   = { &default_values, &const_values };
            for (auto& values : values_array) {
                for (auto& v : *values) {
                    if (exists(block.member_map, v.first)) {
                        UpdateUniform(buf, *bufref, block, v.first, v.second);
                    }
                }
            }
        }
        m_desc.update_op();
    }

    {
        auto& sc           = scene.clearColor;
        m_desc.clear_value = VkClearValue {
            .color = { sc[0], sc[1], sc[2], 1.0f },
        };
        if (m_desc.node->ClearsOutput() || m_desc.node->ShadowCaster())
            m_desc.clear_value = VkClearValue { .color = { 0, 0, 0, 0 } };
    }
    for (auto& tex : releaseTexs()) {
        rr.rt_pool->MarkShareReady(tex);
    }
    setPrepared();
}

void CustomShaderPass::execute(const Device&, RenderingResources& rr) {
    // Skip frame-static passes after their first execution: the output is pinned
    // and already holds the result in SHADER_READ_ONLY for downstream passes.
    if (m_frame_static && m_cached) return;

    if (m_desc.update_op) m_desc.update_op();

    auto&                   cmd    = rr.command;
    auto&                   outext = m_desc.vk_output.extent;
    VkImageSubresourceRange base_srang {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = VK_REMAINING_ARRAY_LAYERS,
        .baseArrayLayer = 0,
        .layerCount     = VK_REMAINING_MIP_LEVELS,
    };
    // Batch image barriers for better performance
    std::vector<VkImageMemoryBarrier> image_barriers;
    image_barriers.reserve(m_desc.vk_textures.size());

    for (usize i = 0; i < m_desc.vk_textures.size(); i++) {
        auto& slot    = m_desc.vk_textures[i];
        int   binding = m_desc.vk_tex_binding[i];
        if (binding < 0) continue;
        if (slot.slots.empty()) continue;
        auto&                 img = slot.getActive();
        VkDescriptorImageInfo desc_img { img.sampler,
                                         img.view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet  wset {
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext           = nullptr,
            .dstSet          = {},
            .dstBinding      = (uint32_t)binding,
            .descriptorCount = 1,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo      = &desc_img,
        };
        cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_desc.pipeline.layout, 0, wset);

        image_barriers.push_back(VkImageMemoryBarrier {
            .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext         = nullptr,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = img.handle,
            .subresourceRange    = base_srang,
        });
    }

    // Single batched barrier call instead of one per texture
    if (! image_barriers.empty()) {
        // inputs may have just been rendered (or copied) by an earlier pass
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0,
                            {},
                            {},
                            image_barriers);
    }

    if (m_desc.ubo_buf) {
        VkDescriptorBufferInfo desc_buf {
            rr.dyn_buf->gpuBuf(),
            m_desc.ubo_buf.offset,
            m_desc.ubo_buf.size,
        };
        VkWriteDescriptorSet wset {
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext           = nullptr,
            .dstSet          = {},
            .dstBinding      = 0,
            .descriptorCount = 1,
            .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .pBufferInfo     = &desc_buf,
        };
        cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_desc.pipeline.layout, 0, wset);
    }

    VkRenderPassBeginInfo pass_begin_info {
        .sType       = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .pNext       = nullptr,
        .renderPass  = *m_desc.pipeline.pass,
        .framebuffer = *m_desc.fb,
        .renderArea =
            VkRect2D {
                .offset = { 0, 0 },
                .extent = { outext.width, outext.height },
            },
        .clearValueCount = 1,
        .pClearValues    = &m_desc.clear_value,
    };
    std::array<VkClearValue, 2> clears { m_desc.clear_value, VkClearValue {} };
    clears[1].depthStencil = { 1.0f, 0 };
    if (m_desc.use_depth) {
        pass_begin_info.clearValueCount = 2;
        pass_begin_info.pClearValues    = clears.data();
        if (m_desc.depth_cleared && *m_desc.depth_cleared != rr.frame_index) {
            *m_desc.depth_cleared      = rr.frame_index;
            pass_begin_info.renderPass = *m_desc.depth_clear_pass;
        }
    }
    cmd.BeginRenderPass(pass_begin_info, VK_SUBPASS_CONTENTS_INLINE);

    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_desc.pipeline.handle);
    VkViewport viewport {
        .x        = 0,
        .y        = (float)outext.height,
        .width    = (float)outext.width,
        .height   = -(float)outext.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor { { 0, 0 }, { outext.width, outext.height } };

    cmd.SetViewport(0, viewport);
    cmd.SetScissor(0, scissor);

    auto gpu_buf = m_desc.dyn_vertex ? rr.dyn_buf->gpuBuf() : rr.vertex_buf->gpuBuf();

    for (usize i = 0; i < m_desc.vertex_bufs.size(); i++) {
        auto& buf = m_desc.vertex_bufs[i];
        cmd.BindVertexBuffers((u32)i, 1, &gpu_buf, &buf.offset);
    }
    // Mural: a layer a scene script hid still runs its pass (keeps the render pass and layout
    // transitions intact) but draws nothing onto the screen.
    const bool hidden = (m_desc.output == SpecTex_Default || m_desc.node->ShadowCaster() ||
                         m_desc.node->ReflectionPass()) &&
                        ! m_desc.node->Visible();
    if (hidden) {
    } else if (m_desc.index_buf) {
        cmd.BindIndexBuffer(gpu_buf, m_desc.index_buf.offset, VK_INDEX_TYPE_UINT16);
        cmd.DrawIndexed(m_desc.draw_count, m_desc.node->Instances(), 0, 0, 0);
    } else {
        cmd.Draw(m_desc.draw_count, m_desc.node->Instances(), 0, 0);
    }

    cmd.EndRenderPass();

    if (m_frame_static) markCached();
}

bool CustomShaderPass::acquireStatic(RenderingResources& rr, const void* data, usize size,
                                     StagingBufferRef& out) {
    if (rr.shared_bufs && data) {
        auto& map = rr.shared_bufs->map;
        if (auto it = map.find(data); it != map.end() && it->second.ref.size >= size) {
            out = it->second.ref;
            it->second.users++;
            m_desc.shared_keys.push_back(data);
            return true;
        }
    }
    if (! rr.vertex_buf->allocateSubRef(size, out)) return false;
    if (! rr.vertex_buf->writeToBuf(out, { (uint8_t*)data, out.size })) return false;
    if (rr.shared_bufs && data && ! rr.shared_bufs->map.count(data)) {
        rr.shared_bufs->map[data] = { out, 1 };
        m_desc.shared_keys.push_back(data);
    }
    return true;
}

void CustomShaderPass::destory(const Device&, RenderingResources& rr) {
    m_desc.update_op = {};
    if (m_desc.dyn_vertex) {
        for (auto& bufref : m_desc.vertex_bufs)
            if (bufref) rr.dyn_buf->unallocateSubRef(bufref);
        if (m_desc.index_buf) rr.dyn_buf->unallocateSubRef(m_desc.index_buf);
    } else {
        // shared uploads go when their last user does
        auto shared = [&](const StagingBufferRef& ref) {
            if (! rr.shared_bufs) return false;
            for (const void* key : m_desc.shared_keys) {
                auto it = rr.shared_bufs->map.find(key);
                if (it != rr.shared_bufs->map.end() && it->second.ref.offset == ref.offset &&
                    it->second.ref.size == ref.size)
                    return true;
            }
            return false;
        };
        for (auto& bufref : m_desc.vertex_bufs)
            if (bufref && ! shared(bufref)) rr.vertex_buf->unallocateSubRef(bufref);
        if (m_desc.index_buf && ! shared(m_desc.index_buf))
            rr.vertex_buf->unallocateSubRef(m_desc.index_buf);
        if (rr.shared_bufs) {
            for (const void* key : m_desc.shared_keys) {
                auto it = rr.shared_bufs->map.find(key);
                if (it == rr.shared_bufs->map.end()) continue;
                if (--it->second.users == 0) {
                    rr.vertex_buf->unallocateSubRef(it->second.ref);
                    rr.shared_bufs->map.erase(it);
                }
            }
        }
        m_desc.shared_keys.clear();
    }
    m_desc.vertex_bufs.clear();
    m_desc.index_buf = {};
    if (m_desc.ubo_buf) rr.dyn_buf->unallocateSubRef(m_desc.ubo_buf);
}

void CustomShaderPass::setDescTex(u32 index, std::string_view tex_key) {
    assert(index < m_desc.textures.size());
    if (index >= m_desc.textures.size()) return;
    m_desc.textures[index] = tex_key;
}
