#pragma once
#include <cstdint>
#include <list>
#include <vector>
#include <memory>
#include <Eigen/Dense>
#include "SceneMesh.h"
#include "SceneCamera.h"

#include "Core/Literals.hpp"
#include "Core/NoCopyMove.hpp"

namespace wallpaper
{

class SceneNode : NoCopy, NoMove {
public:
    SceneNode()
        : m_name(),
          m_dirty(true),
          m_translate(Eigen::Vector3f::Zero()),
          m_scale { 1.0f, 1.0f, 1.0f },
          m_rotation(Eigen::Vector3f::Zero()) {}
    SceneNode(const Eigen::Vector3f& translate, const Eigen::Vector3f& scale,
              const Eigen::Vector3f& rotation, const std::string& name = "")
        : m_name(name),
          m_dirty(true),
          m_translate(translate),
          m_scale(scale),
          m_rotation(rotation) {};

    const auto& Camera() const { return m_cameraName; }
    void        SetCamera(const std::string& name) { m_cameraName = name; }
    void        AddMesh(std::shared_ptr<SceneMesh> mesh) { m_mesh = mesh; }
    void        AppendChild(std::shared_ptr<SceneNode> sub) {
        sub->SetTransformParent(this);
        m_children.push_back(std::move(sub));
    }
    // The transform parent can differ from the draw tree parent. Set it during scene construction.
    void SetTransformParent(SceneNode* parent) {
        const bool was_animated = AnimatedTransform();
        m_parent                = parent;
        m_animatedAncestor      = parent && parent->AnimatedTransform();
        m_dirty                 = true;
        if (was_animated != AnimatedTransform()) {
            for (auto& child : m_children) {
                if (child->m_parent == this) child->SetTransformParent(this);
            }
        }
    }
    Eigen::Matrix4d GetLocalTrans() const;

    const auto& Translate() const { return m_translate; }
    const auto& Rotation() const { return m_rotation; }
    void        SetRotation(Eigen::Vector3f v) { m_rotation = v; }
    void        SetTranslate(Eigen::Vector3f v) { m_translate = v; }
    // Mural: scene scripts move, scale, rotate and hide layers at runtime
    void SetScale(Eigen::Vector3f v) { m_scale = v; }
    void SetVisible(bool v) { m_visible = v; }
    bool Visible() const { return m_visible && (! m_parent || m_parent->Visible()); }
    void SetScriptAnimated() {
        if (m_animatedScript) return;
        const bool was = AnimatedTransform();
        m_animatedScript = true;
        if (! was) {
            for (auto& child : m_children) {
                if (child->m_parent == this) child->SetTransformParent(this);
            }
        }
    }
    void        SetAnimatedScale(float value) {
        m_scale.setConstant(value);
        m_animatedScale = true;
    }
    bool AnimatedTransform() const { return m_animatedScale || m_animatedScript || m_animatedAncestor; }

    // update self modle trans (will update parent before)
    void            UpdateTrans();
    // Mural: mark this node's transform (and its children's) for recomputation
    void MarkDirty() { MarkTransDirty(); }
    Eigen::Matrix4d ModelTrans() const { return m_trans; };

    SceneMesh* Mesh() { return m_mesh.get(); }
    bool       HasMaterial() const { return m_mesh && m_mesh->Material() != nullptr; };

    const auto& GetChildren() const { return m_children; }
    auto&       GetChildren() { return m_children; }

    i32& ID() { return m_id; }

    bool IsOffscreen() const { return m_offscreen; }
    void SetOffscreen(bool v) { m_offscreen = v; }
    // Mural: the pass starts from a transparent target (text drawn into its own layer)
    bool ClearsOutput() const { return m_clearOutput; }
    void SetClearOutput(bool v) { m_clearOutput = v; }
    // Mural: draws depth into the shadow map (the first such draw each frame clears it)
    bool ShadowCaster() const { return m_shadowCaster; }
    void SetShadowCaster(bool v) { m_shadowCaster = v; }
    // Mural: draws the scene mirrored into the planar reflection (first such draw clears it)
    bool ReflectionPass() const { return m_reflectionPass; }
    void SetReflectionPass(bool v) { m_reflectionPass = v; }
    // Mural: instanced draws (one shadow caster draw covers every shadow view)
    u32  Instances() const { return m_instances; }
    void SetInstances(u32 v) { m_instances = v ? v : 1; }

    // Mural: 3D draws (models, layers in a perspective scene) share a depth buffer.
    enum class Cull : u8
    {
        None,
        Back,
        Front
    };
    struct DepthState {
        bool test { false };
        bool write { false };
        Cull cull { Cull::None };
    };
    const DepthState& Depth() const { return m_depth; }
    void              SetDepth(const DepthState& d) { m_depth = d; }
    bool              Uses3D() const { return m_depth.test || m_depth.write; }

    // Mural: a transform applied between the parent's and this node's own (a bone of the
    // parent model this one is attached to). Set every frame while it moves.
    void SetAttachTrans(const Eigen::Matrix4d& m) {
        m_attach      = m;
        m_hasAttach   = true;
        MarkTransDirty();
    }

private:
    // mark self and all children
    void MarkTransDirty();

    i32         m_id { 0 };
    bool        m_offscreen { false };
    bool        m_clearOutput { false };
    bool m_shadowCaster { false };
    bool m_reflectionPass { false };
    u32  m_instances { 1 };
    std::string m_name;

    DepthState      m_depth;
    bool            m_hasAttach { false };
    Eigen::Matrix4d m_attach { Eigen::Matrix4d::Identity() };

    bool            m_dirty;
    // Mural: bumped whenever m_trans changes, so nodes that follow this one as their transform
    // parent without being its children (an effect layer's final pass) notice the change
    uint64_t        m_transVersion { 0 };
    uint64_t        m_parentVersionSeen { ~0ull };
    bool            m_animatedScale { false };
    bool            m_animatedScript { false };
    bool            m_visible { true };
    bool            m_animatedAncestor { false };
    Eigen::Matrix4d m_trans;

    Eigen::Vector3f m_translate { 0.0f, 0.0f, 0.0f };
    Eigen::Vector3f m_scale { 1.0f, 1.0f, 1.0f };
    Eigen::Vector3f m_rotation { 0.0f, 0.0f, 0.0f };

    std::shared_ptr<SceneMesh> m_mesh;

    // specific a camera not active, used for image effect
    std::string m_cameraName;

    SceneNode* m_parent { nullptr };

    std::list<std::shared_ptr<SceneNode>> m_children;
};
} // namespace wallpaper
