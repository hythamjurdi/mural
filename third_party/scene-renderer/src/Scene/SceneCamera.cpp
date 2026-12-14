#include "SceneCamera.h"
#include "SceneNode.h"
#include "Utils/Logging.h"
#include <iostream>
#include "Utils/Eigen.h"

using namespace wallpaper;
using namespace Eigen;

Vector3d SceneCamera::GetPosition() const {
    if (m_lookat) return m_eye;
    if (m_node) {
        return Affine3d(m_node->GetLocalTrans()) * Vector3d::Zero();
    }
    return Vector3d::Zero();
}

Vector3d SceneCamera::GetDirection() const {
    if (m_lookat) return (m_center - m_eye).normalized();
    if (m_node) {
        return (m_node->GetLocalTrans() * Vector4d(0.0f, 0.0f, -1.0f, 0.0f)).head<3>();
    }
    return -Vector3d::UnitZ();
}

Matrix4d SceneCamera::GetViewMatrix() const { return m_viewMat; }

Matrix4d SceneCamera::GetViewProjectionMatrix() const { return m_viewProjectionMat; }

void SceneCamera::CalculateViewProjectionMatrix() {
    // CalculateViewMatrix
    {
        if (m_lookat) {
            // world -> view: rows are the camera axes (looking down -z)
            Vector3d z = (m_eye - m_center).normalized();
            Vector3d x = m_up.cross(z);
            if (x.squaredNorm() < 1e-12) x = Vector3d::UnitX().cross(z);
            x.normalize();
            Vector3d y = z.cross(x);
            m_viewMat.setIdentity();
            m_viewMat.block<1, 3>(0, 0) = x.transpose();
            m_viewMat.block<1, 3>(1, 0) = y.transpose();
            m_viewMat.block<1, 3>(2, 0) = z.transpose();
            m_viewMat(0, 3)             = -x.dot(m_eye);
            m_viewMat(1, 3)             = -y.dot(m_eye);
            m_viewMat(2, 3)             = -z.dot(m_eye);
        } else if (m_node) {
            Affine3d nodeTrans(m_node->GetLocalTrans());
            Vector3d eye    = nodeTrans * Vector3d::Zero();
            Vector3d center = nodeTrans * (-Vector3d::UnitZ());
            Vector3d up     = Vector3d::UnitY();
            m_viewMat       = LookAt(eye, center, up);
        } else
            m_viewMat = Matrix4d::Identity();
    };

    if (m_perspective) {
        m_viewProjectionMat =
            Perspective(Radians(m_fov), m_aspect, m_nearClip, m_farClip) * m_viewMat;
    } else {
        double left         = -m_width / 2.0f;
        double right        = m_width / 2.0f;
        double bottom       = -m_height / 2.0f;
        double up           = m_height / 2.0f;
        m_viewProjectionMat = Ortho(left, right, bottom, up, m_nearClip, m_farClip) * m_viewMat;
    }
    m_viewProjectionMat = m_viewProjectionMat * m_world;
    if (m_sub != Vector4d(-1, -1, 1, 1)) {
        Matrix4d s     = Matrix4d::Identity();
        const double w = m_sub[2] - m_sub[0], h = m_sub[3] - m_sub[1];
        s(0, 0)        = 2.0 / w;
        s(0, 3)        = -(m_sub[2] + m_sub[0]) / w;
        s(1, 1)        = 2.0 / h;
        s(1, 3)        = -(m_sub[3] + m_sub[1]) / h;
        m_viewProjectionMat = s * m_viewProjectionMat;
    }
}

void SceneCamera::Update() { CalculateViewProjectionMatrix(); }

void SceneCamera::AttatchNode(std::shared_ptr<SceneNode> node) {
    if (! node) {
        LOG_ERROR("Attach a null node to camera");
        return;
    }
    m_node = node;
    Update();
}