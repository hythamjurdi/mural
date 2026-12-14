#pragma once
// Mural: runtime state of 3D scenes (Wallpaper Engine "model" objects, lights, cameras).
#include <array>
#include <cstdlib>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>
#include <Eigen/Dense>
#include <nlohmann/json.hpp>

#include "Core/Literals.hpp"
#include "Core/MapSet.hpp"
#include "WPPuppet.hpp"

namespace wallpaper
{

class Scene;
class SceneNode;
class SceneCamera;
class SceneLight;
struct WPModel;

// A Wallpaper Engine timeline curve: keyframes with bezier handles.
class WPTimelineCurve {
public:
    struct Key {
        double frame { 0 };
        double value { 0 };
        double back_x { -1 }, back_y { 0 };
        double front_x { 1 }, front_y { 0 };
    };
    bool   FromJson(const nlohmann::json&);
    void   AddKey(const Key& k) { m_keys.push_back(k); }
    bool   Empty() const { return m_keys.empty(); }
    double Eval(double frame) const;

private:
    std::vector<Key> m_keys;
};

class WPScene3D {
public:
    // Mural: 3D clips are layered like Wallpaper Engine does: each visible layer blends over
    // the layers before it, and only on the bones its clip actually moves (face clips leave
    // the body alone).
    struct PoseLayer {
        const WPPuppet::Animation* anim { nullptr };
        double                     time { 0 };
        double                     rate { 1 };
        double                     blend { 1 };
        bool                       visible { true };
        bool                       additive { false };
        bool                       playing { true };
        int                        src { 0 }; // index in the object's "animationlayers"
        std::vector<bool>          moves;     // per bone
    };
    struct ModelInstance {
        std::shared_ptr<const WPModel> model;
        std::vector<PoseLayer>         layers;
        // bind pose, local to the parent bone
        std::vector<Eigen::Vector3d>    bind_pos, bind_scale;
        std::vector<Eigen::Quaterniond> bind_rot;
        std::vector<float>             bones;  // skinning matrices, 16 floats each
        std::vector<Eigen::Affine3f>   world;  // bone transforms in model space
        std::vector<Eigen::Affine3f>   bind;   // bind pose (inverse of offset_trans)
    };

    struct CameraPath {
        std::array<WPTimelineCurve, 3> eye, center, up;
        WPTimelineCurve                fov;
        double                         fps { 30 };
        double                         length { 0 }; // frames
    };
    struct CameraObject {
        SceneNode*              node { nullptr };
        std::vector<CameraPath> paths;
        bool                    random { true };
        double                  fov { 50 };
        // playback
        bool   active { false };
        usize  path { 0 };
        double time { 0 };
    };

    ModelInstance* AddModel(std::shared_ptr<const WPModel>,
                            std::span<const WPPuppetLayer::AnimationLayer>);
    void           BindMesh(SceneNode* mesh_node, ModelInstance*);
    bool AddAttachment(SceneNode* child, ModelInstance* parent, const std::string& name);
    void AddCamera(CameraObject&&);
    void SetSceneCamera(SceneCamera* cam, const Eigen::Vector3d& eye, const Eigen::Vector3d& center,
                        const Eigen::Vector3d& up, double fov);

    void FrameBegin(Scene&, double dt);
    bool HasCamera() const { return m_camera != nullptr; }
    // eye, center, up of the camera last frame
    std::array<double, 9> CameraState() const;
    // set by a scene script; used while no camera object is playing
    void SetScriptCamera(const std::array<double, 9>& cam);
    // scripts and timelines driving a model's animation layers
    static void SetPoseLayer(ModelInstance*, int src, const double* blend, const bool* visible);
    // getAnimationLayer() operations (see WPSceneScriptHost::AnimLayerApi)
    static double AnimLayerOp(ModelInstance*, int src, int op, double arg);
    // the scene's ambient colour, when a script or timeline changes it
    void                    SetAmbient(const Eigen::Vector3f& c) { m_ambient = c; m_has_ambient = true; }
    const Eigen::Vector3f*  Ambient() const { return m_has_ambient ? &m_ambient : nullptr; }

    const std::vector<float>* BonesFor(const SceneNode*) const;
    const std::array<float, 32>& LightPos() const { return m_light_pos; }
    // Mural: shadows. A directional light gets three cascades (its "cascadedistance"s from the
    // camera), point lights six cube faces each; all are tiles of one atlas drawn in a single
    // instanced draw per caster.
    static constexpr int kShadowViews = 16;
    void AddShadowSun(SceneLight* light, const std::array<double, 3>& cascades) {
        m_sun_light = light;
        m_cascades  = cascades;
    }
    void AddShadowPoint(SceneLight* light) {
        if (m_point_lights.size() < 2) m_point_lights.push_back(light);
    }
    bool HasShadow() const { return m_sun_light || ! m_point_lights.empty(); }
    int  ShadowViewCount() const { return m_scene_depth ? kShadowViews : 3 + 6 * (int)m_point_lights.size(); }
    // Mural: the camera's depth (view 15, for soft particles)
    void SetSceneDepth(bool v) { m_scene_depth = v; }
    const std::array<float, kShadowViews * 16>& ShadowViews() const { return m_shadow_views; }
    const std::array<float, kShadowViews * 4>&  ShadowRects() const { return m_shadow_rects; }
    const std::array<float, kShadowViews * 4>&  ShadowParams() const { return m_shadow_params; }
    const std::array<float, 32>&                ShadowInfo() const { return m_shadow_info; }
    std::array<float, 4> ShadowCascades() const {
        return { (float)m_cascades[0], (float)m_cascades[1], (float)m_cascades[2], 0 };
    }
    std::array<float, 4> ShadowEye() const;
    // Mural: planar reflection camera, mirroring the view camera in the plane y = height
    void SetReflection(SceneCamera* cam, double height) {
        m_reflect_cam    = cam;
        m_reflect_height = height;
    }
    const std::array<float, 32>& LightColor() const { return m_light_color; }
    const std::array<float, 32>& LightSpot() const { return m_light_spot; }

private:
    void UpdateCamera(double dt);
    void Pose(ModelInstance&, double dt);

    std::vector<std::unique_ptr<ModelInstance>> m_models;
    Map<const SceneNode*, ModelInstance*>       m_mesh_models;
    struct Attachment {
        SceneNode*      node;
        ModelInstance*  parent;
        u32             bone;
        Eigen::Affine3f trans;
    };
    std::vector<Attachment>   m_attachments;
    std::vector<CameraObject> m_cameras;

    SceneCamera*    m_camera { nullptr };
    Eigen::Vector3d m_eye { 0, 0, 1 }, m_center { 0, 0, 0 }, m_up { 0, 1, 0 };
    double          m_fov { 50 };
    // MURAL_CAMERA_SEED makes camera path choices repeatable (tests)
    std::mt19937 m_rng { std::getenv("MURAL_CAMERA_SEED")
                             ? (unsigned)std::atoi(std::getenv("MURAL_CAMERA_SEED"))
                             : std::random_device {}() };

    Eigen::Vector3f       m_ambient { 0, 0, 0 };
    bool                  m_has_ambient { false };
    SceneCamera*          m_reflect_cam { nullptr };
    double                m_reflect_height { 0 };
    SceneLight*              m_sun_light { nullptr };
    bool                     m_scene_depth { false };
    std::array<double, 3>    m_cascades { 3, 12, 40 };
    std::vector<SceneLight*> m_point_lights;
    std::array<float, kShadowViews * 16> m_shadow_views {};
    std::array<float, kShadowViews * 4>  m_shadow_rects {};
    std::array<float, kShadowViews * 4>  m_shadow_params {};
    std::array<float, 32>                m_shadow_info {};
    void SetShadowView(int i, const Eigen::Matrix4d& vp, bool perspective, double far);
    void UpdateSunShadow(const Eigen::Vector3d& dir);
    void UpdatePointShadow(int k, const Eigen::Vector3d& pos, double radius);
    std::array<float, 32> m_light_pos {};
    std::array<float, 32> m_light_color {};
    std::array<float, 32> m_light_spot {};
};

} // namespace wallpaper
