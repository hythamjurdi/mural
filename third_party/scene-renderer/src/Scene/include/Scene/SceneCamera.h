#pragma once
#include <cstdint>
#include <vector>
#include <memory>
#include <Eigen/Dense>
#include "SceneImageEffectLayer.h"

namespace wallpaper
{

class SceneNode;

class SceneCamera {
public:
    explicit SceneCamera(i32 width, i32 height, float near, float far)
        : m_width(width),
          m_height(height),
          m_aspect(m_width / m_height),
          m_nearClip(near),
          m_farClip(far),
          m_perspective(false) {}

    explicit SceneCamera(float aspect, float near, float far, float fov)
        : m_aspect(aspect), m_nearClip(near), m_farClip(far), m_fov(fov), m_perspective(true) {}

    SceneCamera(const SceneCamera&) = default;

    void Update();

    void AttatchNode(std::shared_ptr<SceneNode>);

    bool   IsPerspective() const { return m_perspective; }
    double Aspect() const { return m_aspect; }
    double Width() const { return m_width; }
    double Height() const { return m_height; }
    double NearClip() const { return m_nearClip; }
    double FarClip() const { return m_farClip; }
    double Fov() const { return m_fov; }

    void SetWidth(double value) {
        m_width  = value;
        m_aspect = m_width / m_height;
    }
    void SetHeight(double value) {
        m_height = value;
        m_aspect = m_width / m_height;
    }
    void SetAspect(double aspect) { m_aspect = aspect; }
    void SetFov(double value) { m_fov = value; }
    void SetClip(double near, double far) {
        m_nearClip = near;
        m_farClip  = far;
    }

    // Mural: a camera placed by eye/center/up (3D scenes) instead of an attached node
    void SetLookAt(const Eigen::Vector3d& eye, const Eigen::Vector3d& center,
                   const Eigen::Vector3d& up) {
        m_lookat    = true;
        m_eye       = eye;
        m_center    = center;
        m_up        = up;
    }
    bool                   UsesLookAt() const { return m_lookat; }
    const Eigen::Vector3d& Eye() const { return m_eye; }
    const Eigen::Vector3d& Center() const { return m_center; }
    const Eigen::Vector3d& Up() const { return m_up; }

    void  AttatchImgEffect(std::shared_ptr<SceneImageEffectLayer> eff) { m_imgEffect = eff; }
    bool  HasImgEffect() const { return (bool)m_imgEffect; }
    auto& GetImgEffect() { return m_imgEffect; }

    Eigen::Vector3d GetPosition() const;
    Eigen::Vector3d GetDirection() const;

    Eigen::Matrix4d GetViewMatrix() const;
    Eigen::Matrix4d GetViewProjectionMatrix() const;
    // Mural: show only this part of the picture (NDC x0 y0 x1 y1), for a wallpaper spanned
    // across monitors
    void SetSubRect(const Eigen::Vector4d& r) { m_sub = r; }
    const Eigen::Vector4d& SubRect() const { return m_sub; }
    // Mural: a transform applied to the world before the view (planar reflections mirror it)
    void SetWorldTransform(const Eigen::Matrix4d& m) { m_world = m; }

    std::shared_ptr<SceneNode> GetAttachedNode() const { return m_node; }

    void Clone(const SceneCamera& cam) {
        m_width       = cam.m_width;
        m_height      = cam.m_height;
        m_aspect      = cam.m_aspect;
        m_nearClip    = cam.m_nearClip;
        m_farClip     = cam.m_farClip;
        m_perspective = cam.m_perspective;
        m_sub         = cam.m_sub; // Mural: compose layers follow a span / crop-anchor sub-rect too
    }

private:
    void CalculateViewProjectionMatrix();

    double m_width { 1.0f };
    double m_height { 1.0f };
    double m_aspect { 16.0f / 9.0f };
    double m_nearClip { 0.01f };
    double m_farClip { 1000.0f };
    double m_fov { 45.0f };
    bool   m_perspective;

    Eigen::Matrix4d m_viewMat { Eigen::Matrix4d::Identity() };
    Eigen::Matrix4d m_viewProjectionMat { Eigen::Matrix4d::Identity() };
    Eigen::Vector4d m_sub { -1, -1, 1, 1 };
    Eigen::Matrix4d m_world { Eigen::Matrix4d::Identity() };

    bool            m_lookat { false };
    Eigen::Vector3d m_eye { 0, 0, 1 };
    Eigen::Vector3d m_center { 0, 0, 0 };
    Eigen::Vector3d m_up { 0, 1, 0 };

    std::shared_ptr<SceneNode>             m_node;
    std::shared_ptr<SceneImageEffectLayer> m_imgEffect { nullptr };
};
} // namespace wallpaper
