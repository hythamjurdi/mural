#include "WPMdlParser.hpp"
#include "Fs/VFS.h"
#include "Fs/IBinaryStream.h"
#include "Fs/MemBinaryStream.h"
#include "WPCommon.hpp"
#include "Utils/Logging.h"
#include "Scene/SceneMesh.h"
#include "SpecTexs.hpp"
#include "wpscene/WPMaterial.h"
#include "WPShaderParser.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

using namespace wallpaper;

namespace
{
struct TruncatedMdl {};

class MdlStream : public fs::MemBinaryStream {
public:
    using fs::MemBinaryStream::MemBinaryStream;
    usize Read(void* buffer, usize size) override {
        if (size > (usize)(Size() - Tell())) throw TruncatedMdl {};
        return fs::MemBinaryStream::Read(buffer, size);
    }
};

std::optional<WPPuppet::PlayMode> ToPlayMode(std::string_view m) {
    if (m == "loop" || m.empty()) return WPPuppet::PlayMode::Loop;
    if (m == "mirror") return WPPuppet::PlayMode::Mirror;
    if (m == "single") return WPPuppet::PlayMode::Single;

    LOG_ERROR("unknown puppet animation play mode \"%s\"", m.data());
    return std::nullopt;
}

constexpr float pose_tolerance = 1e-4f;

struct BoneBounds {
    Eigen::Vector2f minimum = Eigen::Vector2f::Constant(std::numeric_limits<float>::infinity());
    Eigen::Vector2f maximum = Eigen::Vector2f::Constant(-std::numeric_limits<float>::infinity());
    bool            blended { false };

    void Add(const Eigen::Vector2f& point) {
        minimum = minimum.cwiseMin(point);
        maximum = maximum.cwiseMax(point);
    }

    bool HasArea() const { return ! blended && (maximum.array() > minimum.array()).all(); }

    float Overlap(const BoneBounds& other) const {
        const auto  intersect = maximum.cwiseMin(other.maximum) - minimum.cwiseMax(other.minimum);
        const float area =
            std::min((maximum - minimum).prod(), (other.maximum - other.minimum).prod());
        return intersect.cwiseMax(0.0f).prod() / area;
    }
};

struct ActiveAnimation {
    const WPPuppet::Animation& animation;
    double                     rate;
};

enum class BoneMotion
{
    Other,
    Static,
    Closing
};

struct ClosingBone {
    u32    index;
    double time;
};

BoneMotion ClassifyBone(const std::vector<ActiveAnimation>& animations, usize bone,
                        double& closing_time) {
    for (const auto& active : animations) {
        const auto& frames = active.animation.bframes_array[bone].frames;
        const auto& rest   = frames.front();
        if (! rest.scale.isApprox(Eigen::Vector3f::Ones(), pose_tolerance))
            return BoneMotion::Other;
        if (active.rate == 0.0) continue;
        bool  changes_scale = false;
        float minimum_scale = 1.0f;
        usize closing_frame = 0;
        for (usize i = 0; i < static_cast<usize>(active.animation.length); ++i) {
            const auto& frame = frames[i];
            if (! frame.scale.allFinite() || ! frame.position.allFinite() ||
                ! frame.angle.allFinite() ||
                (frame.position - rest.position).cwiseAbs().maxCoeff() > pose_tolerance ||
                (frame.angle - rest.angle).cwiseAbs().maxCoeff() > pose_tolerance)
                return BoneMotion::Other;
            const auto delta = frame.scale - rest.scale;
            changes_scale |= delta.cwiseAbs().maxCoeff() > pose_tolerance;
            if (const auto frame_scale = frame.scale.minCoeff(); frame_scale < minimum_scale) {
                minimum_scale = frame_scale;
                closing_frame = i;
            }
        }
        if (! changes_scale) continue;
        if (closing_time > 0.0 || minimum_scale < -pose_tolerance || minimum_scale >= 0.1)
            return BoneMotion::Other;
        closing_time =
            static_cast<double>(closing_frame) * active.animation.frame_time / active.rate;
        if (! std::isfinite(closing_time) || closing_time <= 0.0) return BoneMotion::Other;
    }
    return closing_time > 0.0 ? BoneMotion::Closing : BoneMotion::Static;
}

std::vector<u32> BlinkRemap(const WPMdl&                                   mdl,
                            std::span<const WPPuppetLayer::AnimationLayer> layers) {
    if (! mdl.puppet || layers.empty() || mdl.puppet->bones.size() < 3) return {};
    const auto& puppet     = *mdl.puppet;
    const usize bone_count = puppet.bones.size();

    std::vector<ActiveAnimation> active;
    for (const auto& layer : layers) {
        if (! layer.visible) continue;
        if (! std::isfinite(layer.blend) || layer.blend < 0 || layer.blend > 1) return {};
        const auto anim = std::ranges::find(puppet.anims, layer.id, &WPPuppet::Animation::id);
        if (anim == puppet.anims.end()) continue;
        if (layer.cur_time != 0 || ! std::isfinite(layer.rate) || layer.rate < 0 ||
            anim->length <= 0 || anim->bframes_array.size() < bone_count ||
            std::ranges::any_of(
                anim->bframes_array,
                [&](const auto& track) {
                    return track.frames.size() < static_cast<usize>(anim->length);
                }))
            return {};
        if (layer.blend > 0) active.push_back({ *anim, layer.rate });
    }
    if (active.empty()) return {};

    // This compatibility rule is for flat layers without geometry on the root.
    std::vector<BoneBounds> bounds(bone_count);
    for (const auto& vertex : mdl.vertexs) {
        const Eigen::Vector2f point(vertex.position[0], vertex.position[1]);
        const auto            weighted = std::ranges::count_if(vertex.weight, [](float weight) {
            return weight > 0;
        });
        for (usize i = 0; i < vertex.weight.size(); ++i) {
            if (! (vertex.weight[i] > 0)) continue;
            const auto bone = vertex.blend_indices[i];
            if (bone == 0 || bone >= bone_count || ! point.allFinite()) return {};
            auto& box = bounds[bone];
            box.Add(point);
            box.blended |= weighted != 1;
        }
    }

    std::vector<ClosingBone> closing;
    std::vector<u32>         stationary;
    for (u32 bone = 1; bone < bone_count; ++bone) {
        if (! bounds[bone].HasArea()) continue;
        double     closing_time = 0.0;
        const auto motion       = ClassifyBone(active, bone, closing_time);
        if (motion == BoneMotion::Closing) closing.push_back({ bone, closing_time });
        if (motion == BoneMotion::Static) stationary.push_back(bone);
    }
    if (closing.empty()) return {};

    // The eye repair applies only when each closing group has one distinct
    // overlapping stationary group, with no equally good match.
    std::vector<u32> remap(bone_count);
    for (u32 bone = 0; bone < bone_count; ++bone) remap[bone] = bone;
    std::vector<bool> claimed(bone_count);
    for (const auto bone : stationary) {
        u32   target = bone;
        float best   = 0.5f;
        bool  tied   = false;
        for (const auto& [closer, _] : closing) {
            if (puppet.bones[bone].parent != puppet.bones[closer].parent) continue;
            const float overlap = bounds[bone].Overlap(bounds[closer]);
            if (overlap <= 0.5f) continue;
            if (target != bone && std::abs(overlap - best) <= pose_tolerance) {
                tied = true;
            } else if (overlap > best) {
                best   = overlap;
                target = closer;
                tied   = false;
            }
        }
        if (tied) return {};
        if (target == bone) continue;
        if (claimed[target]) return {};
        claimed[target] = true;
        remap[bone]     = target;
    }
    if (! std::ranges::all_of(closing, [&](const ClosingBone& bone) {
            return claimed[bone.index];
        }))
        return {};

    WPPuppetLayer layer(mdl.puppet);
    layer.prepared(layers);
    const auto initial = layer.PoseAt(0.0);
    for (const auto bone : stationary) {
        const auto target = remap[bone];
        if (target == bone) continue;
        const auto identity = Eigen::Matrix4f::Identity();
        if (! initial[bone].matrix().isApprox(identity, pose_tolerance) ||
            ! initial[target].matrix().isApprox(identity, pose_tolerance))
            return {};
    }
    // Confirm that the actual composed GPU transform closes at the candidate
    // frame. A parent or a mix of clips can change the local track's effect.
    std::ranges::sort(closing, {}, &ClosingBone::time);
    double                       sampled_time = 0.0;
    std::vector<Eigen::Affine3f> pose;
    for (const auto& [bone, time] : closing) {
        if (sampled_time != time) {
            if (std::ranges::any_of(layers, [&](const auto& layer) {
                    return layer.visible && ! std::isfinite(time * layer.rate);
                }))
                return {};
            pose         = layer.PoseAt(time);
            sampled_time = time;
        }
        const auto& transform = pose[bone].matrix();
        if (! transform.allFinite() ||
            pose[bone].linear().leftCols<2>().colwise().norm().minCoeff() >= 0.1f)
            return {};
    }
    return remap;
}
} // namespace

// bytes * size
constexpr uint32_t singile_vertex                      = 4 * (3 + 4 + 4 + 2);
constexpr uint32_t singile_indices                     = 2 * 3;
constexpr uint32_t std_format_vertex_size_herald_value = 0x01800009;

// number of bytes in an MDAT attachment after the attachment name
constexpr uint32_t mdat_attachment_data_byte_length = 64;

// alternative consts for alternative mdl format
constexpr uint32_t alt_singile_vertex                  = 4 * (3 + 4 + 4 + 2 + 7);
constexpr uint32_t alt_format_vertex_size_herald_value = 0x0180000F;

constexpr uint32_t singile_bone_frame = 4 * 9;

// Skeleton (MDLS), attachments (MDAT) and animations (MDLA) follow the mesh data in
// both puppets and 3D models.
static bool ParseSkeleton(MdlStream& f, WPMdl& mdl, bool alt_mdl_format, const std::string& str_path,
                          std::vector<WPModelAttachment>* attachments) {
    auto remaining = [&f]() -> u64 {
        return (u64)(f.Size() - f.Tell());
    };
    // Newer MDL formats (MDLV >= 23 / PKGV0022+) insert extra sections between
    // the mesh data and the skeleton.  Scan forward byte-by-byte for the "MDLS"
    // tag rather than assuming it immediately follows the index data.
    bool found_skeleton = false;
    {
        char ring[4] = { 0, 0, 0, 0 };
        char c;
        while (remaining() > 0 && f.Read(&c, 1) == 1) {
            ring[0] = ring[1];
            ring[1] = ring[2];
            ring[2] = ring[3];
            ring[3] = c;
            if (ring[0] == 'M' && ring[1] == 'D' && ring[2] == 'L' && ring[3] == 'S') {
                // Read the remaining 5 bytes of the 9-byte version tag (4 digits + NUL).
                char ver_tail[6] = {};
                f.Read(ver_tail, 5);
                int v = 0;
                std::from_chars(ver_tail, ver_tail + 4, v);
                mdl.mdls       = v;
                found_skeleton = true;
                break;
            }
        }
    }

    // A static 3D model has no skeleton at all.
    if (! found_skeleton && attachments != nullptr) return true;

    size_t bones_file_end = f.ReadUint32();
    (void)bones_file_end;

    uint16_t bones_num = f.ReadUint16();
    // 1 byte
    f.ReadUint16(); // unk

    mdl.puppet  = std::make_shared<WPPuppet>();
    auto& bones = mdl.puppet->bones;
    auto& anims = mdl.puppet->anims;

    if ((u64)bones_num * 78 > remaining()) {
        LOG_ERROR("mdl '%s': bone count %u exceeds file", str_path.c_str(), bones_num);
        return false;
    }
    bones.resize(bones_num);
    for (uint i = 0; i < bones_num; i++) {
        auto&       bone = bones[i];
        std::string name = f.ReadStr();
        f.ReadInt32(); // unk

        bone.parent = f.ReadUint32();
        if (bone.parent >= i && ! bone.noParent()) {
            LOG_ERROR("mdl wrong bone parent index %d, treating as root bone", bone.parent);
            bone.parent = 0xFFFFFFFFu;
        }

        uint32_t size = f.ReadUint32();
        if (size != 64) {
            LOG_ERROR("mdl unsupport bones size: %d", size);
            return false;
        }
        for (auto row : bone.transform.matrix().colwise()) {
            for (auto& x : row) x = f.ReadFloat();
        }

        std::string bone_simulation_json = f.ReadStr();
        /*
        auto trans = bone.transform.translation();
        LOG_INFO("trans: %f %f %f", trans[0], trans[1], trans[2]);
        */
    }

    if (mdl.mdls > 1) {
        int16_t unk = f.ReadInt16();
        if (unk != 0) {
            LOG_INFO("puppet: one unk is not 0, may be wrong");
        }

        uint8_t has_trans = f.ReadUint8();
        if (has_trans) {
            for (uint i = 0; i < bones_num; i++)
                for (uint j = 0; j < 16; j++) f.ReadFloat(); // mat
        }
        uint32_t size_unk = f.ReadUint32();
        if ((u64)size_unk * 12 > remaining()) {
            LOG_ERROR("mdl '%s': bad section count %u", str_path.c_str(), size_unk);
            return false;
        }
        for (uint i = 0; i < size_unk; i++)
            for (int j = 0; j < 3; j++) f.ReadUint32();

        f.ReadUint32(); // unk

        uint8_t has_offset_trans = f.ReadUint8();
        if (has_offset_trans) {
            for (uint i = 0; i < bones_num; i++) {
                for (uint j = 0; j < 3; j++) f.ReadFloat();  // like pos
                for (uint j = 0; j < 16; j++) f.ReadFloat(); // mat
            }
        }

        uint8_t has_index = f.ReadUint8();
        if (has_index) {
            for (uint i = 0; i < bones_num; i++) {
                f.ReadUint32();
            }
        }
    }

    // sometimes there can be one or more zero bytes and/or MDAT sections containing
    // attachments before the MDLA section, so we need to skip them
    std::string mdType = "";
    std::string mdVersion;

    do {
        // A model without an MDLA (animation) section just ends here; reads past
        // EOF return "" forever, so stop instead of spinning on the loader thread.
        if (remaining() == 0) break;
        std::string mdPrefix = f.ReadStr();

        // sometimes there can be other garbage in this gap, so we need to
        // skip over that as well
        if (mdPrefix.length() == 8) {
            mdType    = mdPrefix.substr(0, 4);
            mdVersion = mdPrefix.substr(4, 4);

            if (mdType == "MDAT") {
                f.ReadUint32(); // skip 4 bytes
                uint32_t num_attachments =
                    f.ReadUint16(); // number of attachments in the MDAT section

                for (int i = 0; i < num_attachments; i++) {
                    WPModelAttachment att;
                    att.bone = f.ReadUint16();
                    att.name = f.ReadStr();
                    static_assert(mdat_attachment_data_byte_length == 64);
                    for (auto col : att.transform.matrix().colwise())
                        for (auto& x : col) x = f.ReadFloat();
                    if (attachments) attachments->push_back(std::move(att));
                }
            }
        }
    } while (mdType != "MDLA");

    if (mdType == "MDLA" && mdVersion.length() > 0) {
        auto [end, error] =
            std::from_chars(mdVersion.data(), mdVersion.data() + mdVersion.size(), mdl.mdla);
        if (error != std::errc() || end != mdVersion.data() + mdVersion.size()) {
            LOG_ERROR("mdl '%s': invalid animation version", str_path.c_str());
            return false;
        }
        if (mdl.mdla != 0) {
            uint end_size = f.ReadUint32();
            (void)end_size;

            uint anim_num = f.ReadUint32();
            if ((u64)anim_num * 26 > remaining()) {
                LOG_ERROR("mdl '%s': bad animation count %u", str_path.c_str(), anim_num);
                return false;
            }
            anims.resize(anim_num);
            for (auto& anim : anims) {
                // there can be a variable number of 32-bit 0s between animations
                anim.id = 0;
                while (anim.id == 0 && remaining() >= 4) {
                    anim.id = f.ReadInt32();
                }

                if (anim.id <= 0) {
                    LOG_ERROR("wrong anime id %d", anim.id);
                    return false;
                }
                f.ReadInt32();
                anim.name = f.ReadStr();
                if (anim.name.empty()) {
                    anim.name = f.ReadStr();
                }
                const auto mode = ToPlayMode(f.ReadStr());
                if (! mode) return false;
                anim.mode   = *mode;
                anim.fps    = f.ReadFloat();
                anim.length = f.ReadInt32();
                if (anim.length <= 0 || ! std::isfinite(anim.fps) || anim.fps <= 0.0) {
                    LOG_ERROR("mdl '%s': invalid animation timing", str_path.c_str());
                    return false;
                }
                f.ReadInt32();

                uint32_t b_num = f.ReadUint32();
                if ((u64)b_num * 8 > remaining()) {
                    LOG_ERROR("mdl '%s': bad bone track count %u", str_path.c_str(), b_num);
                    return false;
                }
                anim.bframes_array.resize(b_num);
                for (auto& bframes : anim.bframes_array) {
                    f.ReadInt32();
                    uint32_t byte_size = f.ReadUint32();
                    uint32_t num       = byte_size / singile_bone_frame;
                    if (byte_size > remaining() || byte_size % singile_bone_frame != 0 ||
                        num < (uint32_t)anim.length) {
                        LOG_ERROR("wrong bone frame size %d", byte_size);
                        return false;
                    }
                    bframes.frames.resize(num);
                    for (auto& frame : bframes.frames) {
                        for (auto& v : frame.position) v = f.ReadFloat();
                        for (auto& v : frame.angle) v = f.ReadFloat();
                        for (auto& v : frame.scale) v = f.ReadFloat();
                    }
                }

                // in the alternative MDL format there are 2 empty bytes followed
                // by a variable number of 32-bit 0s between animations. We'll read
                // the two bytes now so that the cursor is aligned to read through the
                // 32-bit 0s in the next iteration
                if (alt_mdl_format) {
                    f.ReadUint8();
                    f.ReadUint8();
                } else if (mdl.mdla == 3) {
                    // In MDLA version 3 there is an extra 8-bit zero between animations.
                    // This will cause the parser to be misaligned moving forward if we don't handle
                    // it here.
                    f.ReadUint8();
                } else {
                    uint32_t unk_extra_uint = f.ReadUint32();
                    if ((u64)unk_extra_uint * 5 > remaining()) {
                        LOG_ERROR("mdl '%s': bad extra count %u", str_path.c_str(), unk_extra_uint);
                        return false;
                    }
                    for (uint i = 0; i < unk_extra_uint; i++) {
                        f.ReadFloat();
                        // data is like: {"$$hashKey":"object:2110","frame":1,"name":"random_anim"}
                        std::string unk_extra = f.ReadStr();
                    }
                    // Mural: MDLA0007 (3D models) adds a 2-byte field, the clip's bounds
                    // (6 floats) and one more byte.
                    if (mdl.mdla >= 7) {
                        f.ReadUint16();
                        for (int i = 0; i < 6; i++) f.ReadFloat();
                        f.ReadUint8();
                    }
                }
            }
        }
    }

    mdl.puppet->prepared();
    return true;
}

bool WPMdlParser::Parse(std::string_view path, fs::VFS& vfs, WPMdl& mdl) try {
    auto str_path = std::string(path);
    auto pfile    = vfs.Open("/assets/" + str_path);
    if (! pfile) return false;
    auto  memfile   = MdlStream(*pfile);
    auto& f         = memfile;
    auto  remaining = [&f]() -> u64 {
        return (u64)(f.Size() - f.Tell());
    };

    mdl.mdlv = ReadMDLVesion(f);
    if (mdl.mdlv <= 0) return false;

    int32_t mdl_flag = f.ReadInt32();
    if (mdl_flag == 9) {
        // Mural: a puppet saved without a skeleton is a plain warped mesh, stored like a 3D
        // model's mesh (bbox, vertex flags, 48-byte vertices). Drawn through one fixed bone.
        f.ReadInt32();
        f.ReadInt32();
        mdl.mat_json_file = f.ReadStr();
        f.ReadInt32();
        for (int i = 0; i < 6; i++) f.ReadFloat();
        const uint32_t vflags = f.ReadUint32();
        const uint32_t vsize  = f.ReadUint32();
        const uint32_t stride = (vflags & 0x01800000u) ? 80u : 48u;
        if (vsize > remaining() || vsize % stride != 0) {
            LOG_ERROR("mdl '%s': unsupported static puppet mesh", str_path.c_str());
            return false;
        }
        mdl.vertexs.resize(vsize / stride);
        for (auto& vert : mdl.vertexs) {
            for (auto& v : vert.position) v = f.ReadFloat();
            for (u32 k = 0; k < (stride - 20) / 4; k++) f.ReadUint32(); // normal, tangent, (skin)
            for (auto& v : vert.texcoord) v = f.ReadFloat();
            vert.blend_indices = { 0, 0, 0, 0 };
            vert.weight        = { 1, 0, 0, 0 };
        }
        const uint32_t isize = f.ReadUint32();
        if (isize > remaining() || isize % singile_indices != 0) {
            LOG_ERROR("mdl '%s': static puppet indices size %u", str_path.c_str(), isize);
            return false;
        }
        mdl.indices.resize(isize / singile_indices);
        for (auto& id : mdl.indices)
            for (auto& v : id) v = f.ReadUint16();
        mdl.puppet = std::make_shared<WPPuppet>();
        mdl.puppet->bones.push_back(WPPuppet::Bone {});
        mdl.puppet->prepared();
        LOG_INFO("read static puppet '%s': %zu vertices", str_path.c_str(), mdl.vertexs.size());
        return true;
    };
    f.ReadInt32(); // unk, 1
    f.ReadInt32(); // unk, 1

    mdl.mat_json_file = f.ReadStr();
    // 0
    f.ReadInt32();

    bool     alt_mdl_format = false;
    uint32_t curr           = f.ReadUint32();

    // if the uint at the normal vertex size position is 0, then this file
    // uses the alternative MDL format, therefore the actual vertex size is
    // located after the herald value, and we'll need to account for other differences later on.
    if (curr == 0) {
        alt_mdl_format = true;
        while (curr != alt_format_vertex_size_herald_value) {
            if (remaining() < 4) {
                LOG_ERROR("mdl '%s': vertex size herald not found", str_path.c_str());
                return false;
            }
            curr = f.ReadUint32();
        }
        curr = f.ReadUint32();
    } else if (curr == std_format_vertex_size_herald_value) {
        curr = f.ReadUint32();
    }

    uint32_t vertex_size = curr;
    if (vertex_size > remaining()) {
        LOG_ERROR("mdl '%s': vertex size %u exceeds file", str_path.c_str(), vertex_size);
        return false;
    }
    if (vertex_size % (alt_mdl_format ? alt_singile_vertex : singile_vertex) != 0) {
        LOG_ERROR("unsupport mdl vertex size %d", vertex_size);
        return false;
    }

    // if using the alternative MDL format, vertexes contain 7 extra 32-bit chunks between
    // position and blend indices
    uint32_t vertex_num = vertex_size / (alt_mdl_format ? alt_singile_vertex : singile_vertex);
    mdl.vertexs.resize(vertex_num);
    for (auto& vert : mdl.vertexs) {
        for (auto& v : vert.position) v = f.ReadFloat();
        if (alt_mdl_format) {
            for (int i = 0; i < 7; i++) f.ReadUint32();
        }
        for (auto& v : vert.blend_indices) v = f.ReadUint32();
        for (auto& v : vert.weight) v = f.ReadFloat();
        for (auto& v : vert.texcoord) v = f.ReadFloat();
    }

    uint32_t indices_size = f.ReadUint32();
    if (indices_size > remaining()) {
        LOG_ERROR("mdl '%s': indices size %u exceeds file", str_path.c_str(), indices_size);
        return false;
    }
    if (indices_size % singile_indices != 0) {
        LOG_ERROR("unsupport mdl indices size %d", indices_size);
        return false;
    }

    uint32_t indices_num = indices_size / singile_indices;
    mdl.indices.resize(indices_num);
    for (auto& id : mdl.indices) {
        for (auto& v : id) v = f.ReadUint16();
    }

    if (! ParseSkeleton(f, mdl, alt_mdl_format, str_path, nullptr)) return false;

    LOG_INFO("read puppet: mdlv: %d, nmdls: %d, mdla: %d, bones: %d, anims: %d",
             mdl.mdlv,
             mdl.mdls,
             mdl.mdla,
             mdl.puppet->bones.size(),
             mdl.puppet->anims.size());
    return true;
} catch (const TruncatedMdl&) {
    LOG_ERROR("mdl '%.*s': truncated data", (int)path.size(), path.data());
    return false;
}

void WPMdlParser::GenPuppetMesh(SceneMesh& mesh, const WPMdl& mdl,
                                std::span<const WPPuppetLayer::AnimationLayer> layers) {
    SceneVertexArray vertex({ { WE_IN_POSITION.data(), VertexType::FLOAT3 },
                              { WE_IN_BLENDINDICES.data(), VertexType::UINT4 },
                              { WE_IN_BLENDWEIGHTS.data(), VertexType::FLOAT4 },
                              { WE_IN_TEXCOORD.data(), VertexType::FLOAT2 } },
                            mdl.vertexs.size());

    // Clamp blend indices to [0, bone_count-1] to prevent OOB GPU array access in
    // g_Bones[a_BlendIndices.x] which causes VK_ERROR_DEVICE_LOST on strict GPU drivers.
    // Unused slots in the MDL may carry sentinel values (e.g. 0xFF) with weight=0.
    const u32  bone_count = mdl.puppet ? (u32)mdl.puppet->bones.size() : 1u;
    const auto remap      = BlinkRemap(mdl, layers);

    std::array<float, 16> one_vert;
    auto to_one = [bone_count, &remap](const WPMdl::Vertex& in, decltype(one_vert)& out) {
        uint offset = 0;
        memcpy(out.data() + 4 * (offset++), in.position.data(), sizeof(in.position));
        std::array<uint32_t, 4> safe_indices;
        for (usize j = 0; j < safe_indices.size(); ++j) {
            const auto bone = in.blend_indices[j] < bone_count ? in.blend_indices[j] : 0u;
            safe_indices[j] = in.weight[j] > 0 && ! remap.empty() ? remap[bone] : bone;
        }
        memcpy(out.data() + 4 * (offset++), safe_indices.data(), sizeof(safe_indices));
        memcpy(out.data() + 4 * (offset++), in.weight.data(), sizeof(in.weight));
        memcpy(out.data() + 4 * (offset++), in.texcoord.data(), sizeof(in.texcoord));
    };
    for (uint i = 0; i < mdl.vertexs.size(); i++) {
        auto& v = mdl.vertexs[i];
        to_one(v, one_vert);
        vertex.SetVertexs(i, one_vert);
    }
    std::vector<uint32_t> indices;
    size_t                u16_count = mdl.indices.size() * 3;
    indices.resize(u16_count / 2 + 1);
    memcpy(indices.data(), mdl.indices.data(), u16_count * sizeof(uint16_t));

    mesh.AddVertexArray(std::move(vertex));
    mesh.AddIndexArray(SceneIndexArray(indices));
}

void WPMdlParser::AddPuppetShaderInfo(WPShaderInfo& info, const WPMdl& mdl) {
    info.combos["SKINNING"]  = "1";
    info.combos["BONECOUNT"] = std::to_string(mdl.puppet->bones.size());
}

void WPMdlParser::AddPuppetMatInfo(wpscene::WPMaterial& mat, const WPMdl& mdl) {
    mat.combos["SKINNING"]  = 1;
    mat.combos["BONECOUNT"] = (i32)mdl.puppet->bones.size();
    mat.use_puppet          = true;
}

bool WPMdlParser::ParseModel(std::string_view path, fs::VFS& vfs, WPModel& model) try {
    auto str_path = std::string(path);
    auto pfile    = vfs.Open("/assets/" + str_path);
    if (! pfile) {
        LOG_ERROR("model '%s' not found", str_path.c_str());
        return false;
    }
    auto  memfile   = MdlStream(*pfile);
    auto& f         = memfile;
    auto  remaining = [&f]() -> u64 {
        return (u64)(f.Size() - f.Tell());
    };

    model.skeleton.mdlv = ReadMDLVesion(f);
    if (model.skeleton.mdlv <= 0) return false;
    const u32 flags = f.ReadUint32();
    (void)flags;
    f.ReadUint32(); // 1
    const u32 mesh_count = f.ReadUint32();
    if (mesh_count == 0 || mesh_count > 4096) {
        LOG_ERROR("model '%s': bad mesh count %u", str_path.c_str(), mesh_count);
        return false;
    }
    model.meshes.resize(mesh_count);
    // Mural: older models (MDLV0004..0014, Wallpaper Engine's own example scenes) have no
    // bounds or per-mesh flags; the header flags say what each vertex holds: 0x1 position,
    // 0x2 normal, 0x4 tangent, 0x8 uv, 0x20 two uvs (the second for a lightmap). They are
    // converted to the layout below (missing normals/tangents filled in).
    if (model.skeleton.mdlv < 20) {
        const bool has_n = flags & 0x2, has_t = flags & 0x4, uv2 = flags & 0x20, uv1 = flags & 0x8;
        const u32  in_stride = 3 + (has_n ? 3 : 0) + (has_t ? 4 : 0) + (uv2 ? 4 : uv1 ? 2 : 0);
        for (auto& mesh : model.meshes) {
            mesh.material = f.ReadStr();
            f.ReadUint32(); // 0
            const u32 vsize = f.ReadUint32();
            if (vsize > remaining() || vsize % (in_stride * 4) != 0) {
                LOG_ERROR("model '%s': unsupported old vertex layout 0x%x (%u bytes)", str_path.c_str(), flags, vsize);
                return false;
            }
            std::vector<float> in(vsize / 4);
            f.Read(in.data(), vsize);
            const u32 count = vsize / 4 / in_stride;
            mesh.uv4        = uv2;
            mesh.stride     = 10 + (uv2 ? 4 : 2);
            mesh.vertices.assign((usize)count * mesh.stride, 0.0f);
            for (u32 v = 0; v < count; v++) {
                const float* src = &in[(usize)v * in_stride];
                float*       dst = &mesh.vertices[(usize)v * mesh.stride];
                u32          k   = 0;
                for (int i = 0; i < 3; i++) dst[i] = src[k++];
                if (has_n) for (int i = 0; i < 3; i++) dst[3 + i] = src[k++];
                else dst[5] = 1.0f;
                if (has_t) for (int i = 0; i < 4; i++) dst[6 + i] = src[k++];
                else { dst[6] = 1.0f; dst[9] = 1.0f; }
                const u32 uvn = uv2 ? 4 : uv1 ? 2 : 0;
                for (u32 i = 0; i < uvn; i++) dst[10 + i] = src[k++];
            }
            const u32 isize = f.ReadUint32();
            if (isize > remaining() || isize % 6 != 0) {
                LOG_ERROR("model '%s': bad index size %u", str_path.c_str(), isize);
                return false;
            }
            mesh.indices.resize(isize / 2);
            f.Read(mesh.indices.data(), isize);
            for (auto& i : mesh.indices)
                if (i >= count) i = 0;
        }
        LOG_INFO("read model '%s' (old format %d): %zu meshes", str_path.c_str(), model.skeleton.mdlv,
                 model.meshes.size());
        return true;
    }
    for (auto& mesh : model.meshes) {
        mesh.material = f.ReadStr();
        f.ReadUint32(); // 0
        for (int i = 0; i < 6; i++) f.ReadFloat(); // bounds
        const u32 vflags = f.ReadUint32();
        const u32 vsize  = f.ReadUint32();
        if (vsize > remaining()) {
            LOG_ERROR("model '%s': vertex size %u exceeds file", str_path.c_str(), vsize);
            return false;
        }
        // 0xf: position, normal, tangent, uv. Bits 0x00800000/0x01000000 add blend
        // indices and weights.
        const bool skinned = (vflags & 0x01800000u) == 0x01800000u;
        const u32  stride  = (skinned ? 20u : 12u) * 4u;
        if ((vflags & 0xffu) != 0xfu || vsize % stride != 0) {
            LOG_ERROR("model '%s': unsupported vertex format 0x%x (%u bytes)",
                      str_path.c_str(),
                      vflags,
                      vsize);
            return false;
        }
        mesh.skinned = skinned;
        mesh.stride  = stride / 4;
        mesh.vertices.resize(vsize / 4);
        f.Read(mesh.vertices.data(), vsize);

        const u32 isize = f.ReadUint32();
        if (isize > remaining() || isize % 6 != 0) {
            LOG_ERROR("model '%s': bad index size %u", str_path.c_str(), isize);
            return false;
        }
        mesh.indices.resize(isize / 2);
        f.Read(mesh.indices.data(), isize);
        const u32 vcount = vsize / stride;
        for (auto& i : mesh.indices)
            if (i >= vcount) i = 0;
        // Unknown per-mesh trailer (always zero so far).
        f.ReadUint16();
        f.ReadUint32();
    }

    if (! ParseSkeleton(f, model.skeleton, false, str_path, &model.attachments)) {
        LOG_ERROR("model '%s': skeleton unreadable, drawing it unanimated", str_path.c_str());
        model.skeleton.puppet = nullptr;
    }
    if (model.skeleton.puppet) {
        const u32 bones = (u32)model.skeleton.puppet->bones.size();
        for (auto& mesh : model.meshes) {
            if (! mesh.skinned) continue;
            for (usize v = 0; v < mesh.vertices.size(); v += mesh.stride) {
                auto* idx = reinterpret_cast<u32*>(&mesh.vertices[v + 10]);
                for (int k = 0; k < 4; k++)
                    if (idx[k] >= bones) idx[k] = 0;
            }
        }
    }
    LOG_INFO("read model '%s': %zu meshes, %zu bones, %zu animations, %zu attachments",
             str_path.c_str(),
             model.meshes.size(),
             model.skeleton.puppet ? model.skeleton.puppet->bones.size() : (usize)0,
             model.skeleton.puppet ? model.skeleton.puppet->anims.size() : (usize)0,
             model.attachments.size());
    return true;
} catch (const TruncatedMdl&) {
    LOG_ERROR("model '%.*s': truncated data", (int)path.size(), path.data());
    return false;
}

void WPMdlParser::GenModelMesh(SceneMesh& mesh, const WPModel& model, usize mesh_index) {
    const auto& src = model.meshes.at(mesh_index);
    std::vector<SceneVertexArray::SceneVertexAttribute> attrs {
        { "a_Position", VertexType::FLOAT3, false },
        { "a_Normal", VertexType::FLOAT3, false },
        { "a_Tangent4", VertexType::FLOAT4, false },
    };
    if (src.skinned) {
        attrs.push_back({ WE_IN_BLENDINDICES.data(), VertexType::UINT4, false });
        attrs.push_back({ WE_IN_BLENDWEIGHTS.data(), VertexType::FLOAT4, false });
    }
    if (src.uv4) attrs.push_back({ "a_TexCoordVec4", VertexType::FLOAT4, false });
    else attrs.push_back({ WE_IN_TEXCOORD.data(), VertexType::FLOAT2, false });
    SceneVertexArray vertex(attrs, src.vertices.size() / src.stride);
    vertex.SetVertexs(0, src.vertices);

    std::vector<uint32_t> indices((src.indices.size() + 1) / 2 + 1, 0);
    memcpy(indices.data(), src.indices.data(), src.indices.size() * sizeof(uint16_t));
    mesh.AddVertexArray(std::move(vertex));
    mesh.AddIndexArray(SceneIndexArray(indices));
}
