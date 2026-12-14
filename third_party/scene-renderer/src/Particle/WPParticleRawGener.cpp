#include "WPParticleRawGener.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <Eigen/Dense>
#include <array>
#include <vector>

#include "Core/Literals.hpp"
#include "SpecTexs.hpp"
#include "ParticleModify.h"
#include "ParticleSystem.h"

#include "Utils/Logging.h"

using namespace wallpaper;
using namespace Eigen;

struct WPGOption {
    bool thick_format { false };
    bool geometry_shader { false };
};

namespace
{
inline void AssignVertexTimes(std::span<float> dst, std::span<const float> src, uint num) noexcept {
    const uint dst_one_size = dst.size() / num;
    for (uint i = 0; i < num; i++) {
        std::copy(src.begin(), src.end(), dst.begin() + i * dst_one_size);
    }
}

inline void AssignVertex(std::span<float> dst, std::span<const float> src, uint num) noexcept {
    const uint dst_one_size = dst.size() / num;
    const uint src_one_size = src.size() / num;
    for (uint i = 0; i < num; i++) {
        std::copy_n(src.begin() + i * src_one_size, src_one_size, dst.begin() + i * dst_one_size);
    }
}

inline usize GenParticleData(std::span<const std::unique_ptr<ParticleInstance>> instances,
                             const ParticleRawGenSpecOp& specOp, WPGOption opt,
                             SceneVertexArray& sv) noexcept {
    std::array<float, 32 * 4> storage;

    float* data = storage.data();

    const auto one_size   = sv.OneSize();
    const auto totle_size = 4 * one_size;
    usize      i { 0 };
    for (const auto& inst : instances) {
        if (inst->IsNoLiveParticle()) continue;

        for (const auto& p : inst->Particles()) {
            if (! ParticleModify::LifetimeOk(p)) {
                continue;
            }

            float lifetime = p.lifetime;
            specOp(p, { &lifetime });

            auto  pos  = inst->GetBoundedData().pos + p.position;
            float size = p.size / 2.0f;

            usize offset = 0;

            // pos
            AssignVertexTimes(
                { data + offset, totle_size }, std::array { pos[0], pos[1], pos[2] }, 4);
            offset += 4;
            // TexCoordVec4
            float      rz = p.rotation[2];
            std::array t { 0.0f, 1.0f, rz, size, 1.0f, 1.0f, rz, size,
                           1.0f, 0.0f, rz, size, 0.0f, 0.0f, rz, size };
            AssignVertex({ data + offset, totle_size }, t, 4);
            offset += 4;

            // color
            AssignVertexTimes({ data + offset, totle_size },
                              std::array { p.color[0], p.color[1], p.color[2], p.alpha },
                              4);
            offset += 4;

            if (opt.thick_format) {
                AssignVertexTimes(
                    { data + offset, totle_size },
                    std::array { p.velocity[0], p.velocity[1], p.velocity[2], lifetime },
                    4);
                offset += 4;
            }
            // TexCoordC2
            AssignVertexTimes(
                { data + offset, totle_size }, std::array { p.rotation[0], p.rotation[1] }, 4);

            sv.SetVertexs((i++) * 4, { data, totle_size });
        }
    }
    return i;
}

// Mural: a rope joins each instance's live particles, in spawn order, with one quad per
// segment. This was switched off, so rope systems (lightning "discharge" presets) fed sprite
// data to the rope shader and drew long stray lines and spiky balls.
inline usize GenRopeParticleData(std::span<const std::unique_ptr<ParticleInstance>> instances,
                                 const ParticleRawGenSpecOp& specOp, WPGOption opt,
                                 SceneVertexArray& sv) noexcept {
    std::array<float, 32 * 4> storage;
    float*                    data       = storage.data();
    const auto                one_size   = sv.OneSize();
    const auto                totle_size = one_size * 4;
    usize                     n { 0 };

    for (const auto& inst : instances) {
        if (inst->IsNoLiveParticle()) continue;
        const auto base = inst->GetBoundedData().pos;

        std::vector<const Particle*> live;
        for (const auto& p : inst->Particles())
            if (ParticleModify::LifetimeOk(p)) live.push_back(&p);
        if (live.size() < 2) continue;

        const float trail_len = (float)live.size();
        for (usize k = 1; k < live.size(); k++) {
            const Particle& sp = *live[k - 1];
            const Particle& ep = *live[k];
            float           size_s = sp.size / 2.0f;
            float           size_e = ep.size / 2.0f;
            float           lifetime = ep.lifetime;
            specOp(ep, { &lifetime });

            Vector3f s_pos = base + Vector3f { sp.position };
            Vector3f e_pos = base + Vector3f { ep.position };
            Vector3f dir   = e_pos - s_pos;
            // control points a third of the way along: a straight segment between the points
            Vector3f scp = s_pos + dir / 3.0f;
            Vector3f ecp = e_pos - dir / 3.0f;
            float    pos_in_trail = (float)(k - 1);

            std::size_t offset = 0;
            // a_PositionVec4: start pos, size
            AssignVertexTimes({ data + offset, totle_size },
                              std::array { s_pos[0], s_pos[1], s_pos[2], size_s }, 4);
            offset += 4;
            // a_TexCoordVec4: end pos, trail length
            AssignVertexTimes({ data + offset, totle_size },
                              std::array { e_pos[0], e_pos[1], e_pos[2], trail_len }, 4);
            offset += 4;
            // a_TexCoordVec4C1: start control point, position in trail
            AssignVertexTimes({ data + offset, totle_size },
                              std::array { scp[0], scp[1], scp[2], pos_in_trail }, 4);
            offset += 4;
            std::array t { 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            if (opt.thick_format) {
                // a_TexCoordVec4C2: end control point, end size
                AssignVertexTimes({ data + offset, totle_size },
                                  std::array { ecp[0], ecp[1], ecp[2], size_e }, 4);
                offset += 4;
                // a_TexCoordVec4C3: end colour
                AssignVertexTimes({ data + offset, totle_size },
                                  std::array { ep.color[0], ep.color[1], ep.color[2], ep.alpha }, 4);
                offset += 4;
                AssignVertex({ data + offset, totle_size }, t, 4);
                offset += 4;
            } else {
                AssignVertexTimes({ data + offset, totle_size },
                                  std::array { ecp[0], ecp[1], ecp[2] }, 4);
                offset += 4;
                AssignVertex({ data + offset, totle_size }, t, 4);
                offset += 4;
            }
            // a_Color: start colour
            AssignVertexTimes({ data + offset, totle_size },
                              std::array { sp.color[0], sp.color[1], sp.color[2], sp.alpha }, 4);
            sv.SetVertexs((n++) * 4, { data, totle_size });
        }
    }
    return n;
}

inline void updateIndexArray(uint16_t index, size_t count, SceneIndexArray& iarray) noexcept {
    constexpr size_t single_size = 6;
    const uint16_t   cv          = index * 4;

    std::array<uint16_t, single_size> single;
    // 0 1 3
    // 1 2 3
    single[0] = cv;
    single[1] = cv + 1;
    single[2] = cv + 3;
    single[3] = cv + 1;
    single[4] = cv + 2;
    single[5] = cv + 3;
    // every particle
    for (uint16_t i = index; i < count; i++) {
        iarray.AssignHalf(i * single_size, single);
        for (auto& x : single) x += 4;
    }
}
} // namespace

void WPParticleRawGener::GenGLData(std::span<const std::unique_ptr<ParticleInstance>> instances,
                                   SceneMesh& mesh, ParticleRawGenSpecOp& specOp) {
    auto& sv = mesh.GetVertexArray(0);
    auto& si = mesh.GetIndexArray(0);

    WPGOption opt;

    opt.thick_format = sv.GetOption(WE_CB_THICK_FORMAT);

    usize particle_num { 0 };

    if (sv.GetOption(WE_PRENDER_ROPE))
        particle_num = GenRopeParticleData(instances, specOp, opt, sv);
    else
        particle_num += GenParticleData(instances, specOp, opt, sv);

    // LOG_INFO("num: %d", particle_num);

    u16 indexNum = (si.DataCount() * 2) / 6;
    if (particle_num > indexNum) {
        updateIndexArray(indexNum, particle_num, si);
    }
    si.SetRenderDataCount(particle_num * 6 / 2);
}
