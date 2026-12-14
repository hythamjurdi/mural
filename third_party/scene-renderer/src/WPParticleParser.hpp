#pragma once
#include "Particle/ParticleEmitter.h"
#include "wpscene/WPParticleObject.h"

namespace wallpaper
{
class WPParticleParser {
public:
    static ParticleInitOp     genParticleInitOp(const nlohmann::json&);
    // Mural: lines particles up between two control points (lightning "discharge" presets)
    static ParticleInitOp genMapSequenceInitOp(const nlohmann::json&,
                                               std::span<ParticleControlpoint> cps);
    static ParticleOperatorOp genParticleOperatorOp(const nlohmann::json&,
                                                    const wpscene::ParticleInstanceoverride&);
    static ParticleEmittOp    genParticleEmittOp(const wpscene::Emitter&, bool sort = false);
    static ParticleInitOp     genOverrideInitOp(const wpscene::ParticleInstanceoverride&);
};
} // namespace wallpaper
