#include "WPScene3D.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "Scene/Scene.h"
#include "Scene/SceneCamera.h"
#include "Scene/SceneLight.hpp"
#include "Scene/SceneNode.h"
#include "Utils/Logging.h"
#include "Utils/Eigen.h"
#include "WPMdlParser.hpp"

using namespace wallpaper;
using namespace Eigen;

bool WPTimelineCurve::FromJson(const nlohmann::json& json) {
    m_keys.clear();
    if (! json.is_array()) return false;
    for (const auto& j : json) {
        if (! j.is_object() || ! j.contains("frame") || ! j.contains("value")) continue;
        Key k;
        k.frame = j.at("frame").get<double>();
        if (! j.at("value").is_number()) continue;
        k.value = j.at("value").get<double>();
        if (j.contains("back") && j.at("back").is_object()) {
            k.back_x = j.at("back").value("x", -1.0);
            k.back_y = j.at("back").value("y", 0.0);
        }
        if (j.contains("front") && j.at("front").is_object()) {
            k.front_x = j.at("front").value("x", 1.0);
            k.front_y = j.at("front").value("y", 0.0);
        }
        m_keys.push_back(k);
    }
    std::sort(m_keys.begin(), m_keys.end(), [](const Key& a, const Key& b) {
        return a.frame < b.frame;
    });
    return ! m_keys.empty();
}

double WPTimelineCurve::Eval(double frame) const {
    if (m_keys.empty()) return 0.0;
    if (frame <= m_keys.front().frame) return m_keys.front().value;
    if (frame >= m_keys.back().frame) return m_keys.back().value;
    usize i = 1;
    while (i < m_keys.size() && m_keys[i].frame < frame) i++;
    const Key&   a   = m_keys[i - 1];
    const Key&   b   = m_keys[i];
    const double seg = b.frame - a.frame;
    if (seg <= 0) return b.value;
    // Cubic bezier through the handles. Handle x is a fraction of the segment.
    const double x0 = a.frame, x3 = b.frame;
    const double x1 = a.frame + std::clamp(a.front_x, 0.0, 1.0) * seg;
    const double x2 = b.frame + std::clamp(b.back_x, -1.0, 0.0) * seg;
    const double y0 = a.value, y3 = b.value;
    const double y1 = a.value + a.front_y;
    const double y2 = b.value + b.back_y;
    auto bez = [](double p0, double p1, double p2, double p3, double t) {
        const double u = 1.0 - t;
        return u * u * u * p0 + 3 * u * u * t * p1 + 3 * u * t * t * p2 + t * t * t * p3;
    };
    double lo = 0.0, hi = 1.0, t = (frame - x0) / seg;
    for (int it = 0; it < 32; it++) {
        t             = 0.5 * (lo + hi);
        const double x = bez(x0, x1, x2, x3, t);
        if (x < frame) lo = t;
        else hi = t;
    }
    return bez(y0, y1, y2, y3, t);
}

WPScene3D::ModelInstance*
WPScene3D::AddModel(std::shared_ptr<const WPModel>                 model,
                    std::span<const WPPuppetLayer::AnimationLayer> layers) {
    auto inst   = std::make_unique<ModelInstance>();
    inst->model = model;
    if (model->Skinned()) {
        auto&       puppet = model->skeleton.puppet;
        const usize n      = puppet->bones.size();
        inst->bind_pos.resize(n);
        inst->bind_rot.resize(n);
        inst->bind_scale.resize(n);
        for (usize i = 0; i < n; i++) {
            const Matrix3d lin = puppet->bones[i].transform.linear().cast<double>();
            Vector3d       sc(lin.col(0).norm(), lin.col(1).norm(), lin.col(2).norm());
            for (int k = 0; k < 3; k++)
                if (sc[k] < 1e-12) sc[k] = 1.0;
            Matrix3d rot = lin;
            for (int k = 0; k < 3; k++) rot.col(k) /= sc[k];
            if (rot.determinant() < 0) {
                sc[0] = -sc[0];
                rot.col(0) = -rot.col(0);
            }
            inst->bind_pos[i]   = puppet->bones[i].transform.translation().cast<double>();
            inst->bind_rot[i]   = Quaterniond(rot).normalized();
            inst->bind_scale[i] = sc;
        }
        for (usize li = 0; li < layers.size(); li++) {
            const auto& l = layers[li];
            PoseLayer   pl;
            pl.src        = (int)li;
            for (const auto& a : puppet->anims)
                if (a.id == l.id) pl.anim = &a;
            if (! pl.anim) continue;
            pl.rate    = l.rate;
            pl.additive = l.additive;
            pl.blend    = l.additive ? std::clamp(l.blend, -1.0, 1.0) : std::clamp(l.blend, 0.0, 1.0);
            pl.visible  = l.visible;
            pl.moves.assign(n, false);
            for (usize b = 0; b < n && b < pl.anim->bframes_array.size(); b++) {
                for (const auto& f : pl.anim->bframes_array[b].frames) {
                    const bool moved =
                        (f.position.cast<double>() - inst->bind_pos[b]).cwiseAbs().maxCoeff() >
                            1e-4 * std::max(1.0, inst->bind_pos[b].cwiseAbs().maxCoeff()) ||
                        std::abs(std::abs(f.quaternion.normalized().dot(inst->bind_rot[b])) - 1.0) >
                            1e-6 ||
                        (f.scale.cast<double>() - inst->bind_scale[b].cwiseAbs()).cwiseAbs().maxCoeff() >
                            1e-4;
                    if (moved) {
                        pl.moves[b] = true;
                        break;
                    }
                }
            }
            inst->layers.push_back(std::move(pl));
        }
        inst->bones.assign(n * 16, 0.0f);
        inst->world.assign(n, Affine3f::Identity());
        inst->bind.resize(n);
        for (usize i = 0; i < n; i++) inst->bind[i] = puppet->bones[i].offset_trans.inverse();
        for (usize i = 0; i < n; i++) {
            Eigen::Map<Matrix4f>(inst->bones.data() + i * 16).setIdentity();
            inst->world[i] = inst->bind[i];
        }
    }
    m_models.push_back(std::move(inst));
    return m_models.back().get();
}

void WPScene3D::BindMesh(SceneNode* mesh_node, ModelInstance* inst) {
    m_mesh_models[mesh_node] = inst;
}

bool WPScene3D::AddAttachment(SceneNode* child, ModelInstance* parent, const std::string& name) {
    if (! parent || ! parent->model) return false;
    for (const auto& att : parent->model->attachments) {
        if (att.name != name) continue;
        m_attachments.push_back({ child, parent, att.bone, att.transform });
        return true;
    }
    // Some scenes name a bone directly.
    if (parent->model->Skinned()) {
        LOG_INFO("attachment '%s' not found in model", name.c_str());
    }
    return false;
}

void WPScene3D::AddCamera(CameraObject&& cam) { m_cameras.push_back(std::move(cam)); }

void WPScene3D::SetSceneCamera(SceneCamera* cam, const Vector3d& eye, const Vector3d& center,
                               const Vector3d& up, double fov) {
    m_camera = cam;
    m_eye    = eye;
    m_center = center;
    m_up     = up;
    m_fov    = fov;
    if (m_camera) {
        m_camera->SetLookAt(eye, center, up);
        m_camera->SetFov(fov);
        m_camera->Update();
    }
}

const std::vector<float>* WPScene3D::BonesFor(const SceneNode* node) const {
    auto it = m_mesh_models.find(node);
    if (it == m_mesh_models.end() || it->second->bones.empty()) return nullptr;
    return &it->second->bones;
}

void WPScene3D::UpdateCamera(double dt) {
    if (! m_camera) return;
    CameraObject* active = nullptr;
    for (auto& cam : m_cameras) {
        const bool visible = cam.node && cam.node->Visible();
        if (visible && ! active) {
            active = &cam;
            if (! cam.active) {
                // (re)started: begin with a random path
                cam.active = true;
                cam.time   = 0;
                if (cam.random && cam.paths.size() > 1)
                    cam.path = std::uniform_int_distribution<usize>(0, cam.paths.size() - 1)(m_rng);
            }
        } else {
            cam.active = false;
        }
    }

    Vector3d eye = m_eye, center = m_center, up = m_up;
    double   fov = m_fov;
    if (active) {
        active->node->UpdateTrans();
        // Camera paths are given in the camera's parent space.
        const Matrix4d own    = active->node->ModelTrans();
        const Matrix4d local  = active->node->GetLocalTrans();
        const Matrix4d parent = own * local.inverse();
        auto           toW    = [&](const Vector3d& p) {
            return (parent * p.homogeneous()).head<3>();
        };
        if (! active->paths.empty()) {
            auto& path = active->paths[active->path % active->paths.size()];
            active->time += dt;
            double frame = active->time * path.fps;
            if (path.length > 0 && frame >= path.length) {
                active->time = 0;
                frame        = 0;
                if (active->paths.size() > 1) {
                    usize next = active->path;
                    if (active->random) {
                        while (next == active->path)
                            next = std::uniform_int_distribution<usize>(
                                0, active->paths.size() - 1)(m_rng);
                    } else {
                        next = (active->path + 1) % active->paths.size();
                    }
                    active->path = next;
                }
            }
            auto& p = active->paths[active->path % active->paths.size()];
            Vector3d e, c, u;
            for (int i = 0; i < 3; i++) {
                e[i] = p.eye[i].Eval(frame);
                c[i] = p.center[i].Eval(frame);
                u[i] = p.up[i].Empty() ? (i == 1 ? 1.0 : 0.0) : p.up[i].Eval(frame);
            }
            eye    = toW(e);
            center = toW(c);
            up     = (parent.block<3, 3>(0, 0) * u).normalized();
            fov    = p.fov.Empty() ? active->fov : p.fov.Eval(frame);
        } else {
            // A fixed camera: looks down its -z axis.
            eye    = (own * Vector4d(0, 0, 0, 1)).head<3>();
            center = (own * Vector4d(0, 0, -1, 1)).head<3>();
            up     = own.block<3, 3>(0, 0) * Vector3d::UnitY();
            fov    = active->fov;
        }
    }
    if (up.squaredNorm() < 1e-12) up = Vector3d::UnitY();
    m_camera->SetLookAt(eye, center, up.normalized());
    m_camera->SetFov(fov);
    m_camera->Update();
    if (m_reflect_cam) {
        // the same view of the world mirrored in y = h
        Matrix4d r = Matrix4d::Identity();
        r(1, 1)    = -1;
        r(1, 3)    = 2.0 * m_reflect_height;
        m_reflect_cam->SetLookAt(m_camera->Eye(), m_camera->Center(), m_camera->Up());
        m_reflect_cam->SetFov(m_camera->Fov());
        m_reflect_cam->SetAspect(m_camera->Aspect());
        m_reflect_cam->SetClip(m_camera->NearClip(), m_camera->FarClip());
        m_reflect_cam->SetSubRect(m_camera->SubRect());
        m_reflect_cam->SetWorldTransform(r);
        m_reflect_cam->Update();
    }
}

void WPScene3D::Pose(ModelInstance& inst, double dt) {
    const auto& puppet = *inst.model->skeleton.puppet;
    const usize n      = puppet.bones.size();
    struct Interp {
        WPPuppet::Animation::InterpolationInfo info;
    };
    std::vector<Interp> interp(inst.layers.size());
    for (usize l = 0; l < inst.layers.size(); l++) {
        auto& layer = inst.layers[l];
        if (! layer.visible || (layer.additive ? layer.blend == 0 : layer.blend <= 0)) continue;
        if (layer.playing) layer.time += dt * layer.rate;
        interp[l].info = layer.anim->getInterpolationInfo(&layer.time);
    }
    std::vector<Affine3d> world(n);
    for (usize b = 0; b < n; b++) {
        Vector3d    pos = inst.bind_pos[b], scale = inst.bind_scale[b];
        Quaterniond rot = inst.bind_rot[b];
        for (usize l = 0; l < inst.layers.size(); l++) {
            const auto& layer = inst.layers[l];
            if (! layer.visible || ! layer.moves[b]) continue;
            if (layer.additive ? layer.blend == 0 : layer.blend <= 0) continue;
            const auto& frames = layer.anim->bframes_array[b].frames;
            const auto& info   = interp[l].info;
            if ((usize)info.frame_a >= frames.size() || (usize)info.frame_b >= frames.size())
                continue;
            const auto&  fa = frames[(usize)info.frame_a];
            const auto&  fb = frames[(usize)info.frame_b];
            const double t  = info.t;
            const Vector3d    sp = (fa.position * (1 - t) + fb.position * t).cast<double>();
            const Vector3d    ss = (fa.scale * (1 - t) + fb.scale * t).cast<double>();
            const Quaterniond sr = fa.quaternion.slerp(t, fb.quaternion);
            if (layer.additive) {
                // a pose relative to the bind pose, scaled by the blend (negative mirrors it)
                const double      w     = layer.blend;
                const Quaterniond delta = inst.bind_rot[b].conjugate() * sr;
                Quaterniond       part  = Quaterniond::Identity().slerp(std::abs(w), delta);
                if (w < 0) part = part.conjugate();
                pos   = pos + (sp - inst.bind_pos[b]) * w;
                const Vector3d ratio = ss.cwiseAbs().cwiseQuotient(inst.bind_scale[b].cwiseAbs());
                scale = scale.cwiseProduct(
                    (Vector3d::Ones() + (ratio - Vector3d::Ones()) * w).cwiseMax(0.01));
                rot   = rot * part;
                continue;
            }
            pos   = pos + (sp - pos) * layer.blend;
            scale = scale + (ss - scale) * layer.blend;
            rot   = rot.slerp(layer.blend, sr);
        }
        Affine3d local = Affine3d::Identity();
        local.translate(pos);
        local.rotate(rot.normalized());
        local.scale(scale);
        const auto& bone = puppet.bones[b];
        world[b] = (bone.noParent() || bone.parent >= b) ? local : world[bone.parent] * local;
    }
    for (usize b = 0; b < n; b++) {
        const Affine3f w = world[b].cast<float>();
        inst.world[b]    = w;
        Eigen::Map<Matrix4f>(inst.bones.data() + b * 16) = (w * puppet.bones[b].offset_trans).matrix();
    }
}

void WPScene3D::FrameBegin(Scene& scene, double dt) {
    // model poses
    for (auto& inst : m_models) {
        if (inst->bones.empty()) continue;
        Pose(*inst, dt);
    }
    for (auto& att : m_attachments) {
        Affine3f t = att.trans;
        if (att.bone < att.parent->world.size()) t = att.parent->world[att.bone] * att.trans;
        att.node->SetAttachTrans(t.matrix().cast<double>());
    }

    UpdateCamera(dt);

    // lights: pos.xyz + type (1 point, 2 directional, 3 spot), color*intensity + radius,
    // spot direction + exponent
    m_light_pos.fill(0.0f);
    m_light_color.fill(0.0f);
    m_light_spot.fill(0.0f);
    usize n = 0;
    m_shadow_info.fill(-1.0f);
    if (m_scene_depth && m_camera)
        SetShadowView(kShadowViews - 1, m_camera->GetViewProjectionMatrix(), true, m_camera->FarClip());
    if (m_sun_light || ! m_point_lights.empty() || m_scene_depth) {
        // atlas tiles: the sun's cascades in the left half (1024² each), cube faces in the
        // right half (512² each); u0 v0 u1 v1
        for (int i = 0; i < kShadowViews; i++) {
            float u0, v0, sz_u, sz_v;
            if (i < 3) {
                u0 = (float)(i % 2) * 0.25f;
                v0 = (float)(i / 2) * 0.5f;
                sz_u = 0.25f;
                sz_v = 0.5f;
            } else {
                const int t = i - 3;
                u0 = 0.5f + (float)(t % 4) * 0.125f;
                v0 = (float)(t / 4) * 0.25f;
                sz_u = 0.125f;
                sz_v = 0.25f;
            }
            m_shadow_rects[(usize)i * 4 + 0] = u0;
            m_shadow_rects[(usize)i * 4 + 1] = v0;
            m_shadow_rects[(usize)i * 4 + 2] = u0 + sz_u;
            m_shadow_rects[(usize)i * 4 + 3] = v0 + sz_v;
        }
    }
    for (auto& l : scene.lights) {
        if (n == 8) break;
        auto* node = l->node();
        if (! node || ! node->Visible()) continue;
        node->UpdateTrans();
        const Matrix4d m   = node->ModelTrans();
        const Vector3d pos = m.block<3, 1>(0, 3);
        // A light shines along its +x axis.
        Vector3d dir = m.block<3, 3>(0, 0) * Vector3d::UnitX();
        if (dir.squaredNorm() > 1e-12) dir.normalize();
        const Vector3f color = l->color() * l->intensity();
        float          type  = 1.0f;
        Vector3d       p     = pos;
        switch (l->type()) {
        case SceneLight::Type::Directional:
            type = 2.0f;
            p    = -dir;
            break;
        case SceneLight::Type::Spot: type = 3.0f; break;
        default: break;
        }
        for (int i = 0; i < 3; i++) {
            m_light_pos[n * 4 + i]   = (float)p[i];
            m_light_color[n * 4 + i] = color[i];
            m_light_spot[n * 4 + i]  = (float)dir[i];
        }
        m_light_pos[n * 4 + 3]   = type;
        m_light_color[n * 4 + 3] = std::max(l->radius(), 0.0001f);
        m_light_spot[n * 4 + 3]  = l->exponent();
        if (l.get() == m_sun_light && l->type() == SceneLight::Type::Directional) {
            m_shadow_info[n * 4 + 0] = 0;
            m_shadow_info[n * 4 + 1] = 1;
            UpdateSunShadow(dir);
        }
        for (usize k = 0; k < m_point_lights.size(); k++) {
            if (l.get() != m_point_lights[k] || l->type() == SceneLight::Type::Directional) continue;
            m_shadow_info[n * 4 + 0] = (float)(3 + 6 * k);
            m_shadow_info[n * 4 + 1] = 2;
            UpdatePointShadow((int)k, pos, std::max(0.1f, l->radius()));
        }
        n++;
    }
}

void WPScene3D::SetShadowView(int i, const Matrix4d& vp, bool perspective, double far) {
    if (i < 0 || i >= kShadowViews) return;
    const Matrix4f m = vp.cast<float>();
    std::copy(m.data(), m.data() + 16, m_shadow_views.begin() + i * 16);
    m_shadow_params[(usize)i * 4 + 0] = perspective ? 1.0f : 0.0f;
    m_shadow_params[(usize)i * 4 + 1] = (float)far;
}

std::array<float, 4> WPScene3D::ShadowEye() const {
    Vector3d e = m_eye;
    if (m_camera && m_camera->UsesLookAt()) e = m_camera->Eye();
    return { (float)e.x(), (float)e.y(), (float)e.z(), 1.0f };
}

void WPScene3D::UpdateSunShadow(const Vector3d& dir_in) {
    if (! m_camera) return;
    Vector3d dir = dir_in.squaredNorm() > 1e-12 ? dir_in.normalized() : Vector3d(0, -1, 0);
    Vector3d e = m_eye, c = m_center;
    if (m_camera->UsesLookAt()) {
        e = m_camera->Eye();
        c = m_camera->Center();
    }
    Vector3d fwd = c - e;
    if (fwd.squaredNorm() < 1e-12) fwd = Vector3d(0, 0, -1);
    fwd.normalize();
    const double half_fov = std::max(1.0, std::min(170.0, m_camera->Fov())) * M_PI / 360.0;
    const double aspect   = std::max(0.1, m_camera->Aspect());
    Vector3d     up       = std::abs(dir.y()) > 0.99 ? Vector3d::UnitZ() : Vector3d::UnitY();
    Vector3d     lx       = up.cross(-dir).normalized();
    Vector3d     ly       = (-dir).cross(lx).normalized();
    for (int ci = 0; ci < 3; ci++) {
        // a sphere around the view from the camera out to this cascade's distance
        const double far    = std::max(0.1, m_cascades[(usize)ci]);
        const double far_h  = std::tan(half_fov) * far;
        const double far_w  = far_h * aspect;
        const double center = std::min(far, far * 0.5 + (far_w * far_w + far_h * far_h) / (2.0 * far));
        const double radius = std::sqrt((far - center) * (far - center) + far_w * far_w + far_h * far_h);
        Vector3d     mid    = e + fwd * center;
        // whole texels, so edges don't shimmer as the camera moves
        const double texel = 2.0 * radius / 1024.0;
        const double px    = std::floor(mid.dot(lx) / texel) * texel;
        const double py    = std::floor(mid.dot(ly) / texel) * texel;
        mid                = lx * px + ly * py + dir * mid.dot(dir);
        const double back  = std::max(radius * 4.0, 50.0);
        const Matrix4d view = LookAt(mid - dir * back, mid, ly);
        const Matrix4d proj = Ortho(-radius, radius, -radius, radius, 0.01, back + radius);
        SetShadowView(ci, proj * view, false, back + radius);
    }
}

void WPScene3D::UpdatePointShadow(int k, const Vector3d& pos, double radius) {
    static const std::array<std::pair<Vector3d, Vector3d>, 6> faces { {
        { Vector3d(1, 0, 0), Vector3d(0, 1, 0) },
        { Vector3d(-1, 0, 0), Vector3d(0, 1, 0) },
        { Vector3d(0, 1, 0), Vector3d(0, 0, -1) },
        { Vector3d(0, -1, 0), Vector3d(0, 0, 1) },
        { Vector3d(0, 0, 1), Vector3d(0, 1, 0) },
        { Vector3d(0, 0, -1), Vector3d(0, 1, 0) },
    } };
    // a little wider than 90° so the filter doesn't run off a face
    const Matrix4d proj = Perspective(Radians(95.0), 1.0, 0.02, radius);
    for (int f = 0; f < 6; f++) {
        const Matrix4d view = LookAt(pos, pos + faces[(usize)f].first, faces[(usize)f].second);
        SetShadowView(3 + 6 * k + f, proj * view, true, radius);
    }
}

std::array<double, 9> WPScene3D::CameraState() const {
    Vector3d e = m_eye, c = m_center, u = m_up;
    if (m_camera && m_camera->UsesLookAt()) {
        e = m_camera->Eye();
        c = m_camera->Center();
        u = m_camera->Up();
    }
    return { e.x(), e.y(), e.z(), c.x(), c.y(), c.z(), u.x(), u.y(), u.z() };
}

void WPScene3D::SetScriptCamera(const std::array<double, 9>& cam) {
    m_eye    = Vector3d(cam[0], cam[1], cam[2]);
    m_center = Vector3d(cam[3], cam[4], cam[5]);
    m_up     = Vector3d(cam[6], cam[7], cam[8]);
    if ((m_eye - m_center).squaredNorm() < 1e-12) m_center = m_eye - Vector3d::UnitZ();
}

void WPScene3D::SetPoseLayer(ModelInstance* inst, int src, const double* blend, const bool* visible) {
    if (! inst) return;
    for (auto& l : inst->layers) {
        if (l.src != src) continue;
        if (blend) l.blend = l.additive ? std::clamp(*blend, -1.0, 1.0) : std::clamp(*blend, 0.0, 1.0);
        if (visible) l.visible = *visible;
    }
}

double WPScene3D::AnimLayerOp(ModelInstance* inst, int src, int op, double arg) {
    if (! inst) return 0;
    for (auto& l : inst->layers) {
        if (l.src != src || ! l.anim) continue;
        const double fps = l.anim->fps > 0 ? l.anim->fps : 30.0;
        switch (op) {
        case 0: return l.time * fps;
        case 1: l.time = std::clamp(arg, 0.0, (double)l.anim->length) / fps; return 0;
        case 2: return l.rate;
        case 3: l.rate = arg; return 0;
        case 4: return l.blend;
        case 5: SetPoseLayer(inst, src, &arg, nullptr); return 0;
        case 6: return l.visible ? 1 : 0;
        case 7: {
            const bool v = arg != 0;
            SetPoseLayer(inst, src, nullptr, &v);
            return 0;
        }
        case 8: l.playing = true; return 0;
        case 9: l.playing = false; return 0;
        case 10: l.playing = false; l.time = 0; return 0;
        case 11: return l.playing ? 1 : 0;
        case 12: return l.anim->length;
        case 13: return fps;
        default: return 0;
        }
    }
    return 0;
}
