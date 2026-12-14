#pragma once
#include <map>
// Mural: runs Wallpaper Engine "SceneScript" (JavaScript) property scripts with QuickJS.
//
// Windows Wallpaper Engine lets a scene attach a small ES module to a layer property
// (origin, scale, angles, visible, alpha, color, text) or to an effect's shader constant.
// Each frame the module's update(value) returns the new value. Scripts can read and write
// other layers through thisScene.getLayer(name), which is how many scenes drive animation
// (a hidden "noise" layer whose angles feed effects on visible layers, blinking, a
// helicopter flying across, a live clock...).
//
// The host owns one QuickJS runtime per scene. It is used from one thread at a time: the
// scene loader registers scripts and calls Start(); after that only the render thread
// calls Update().

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "Core/Literals.hpp"
#include "Type.hpp"

namespace wallpaper
{
class SceneNode;
class WPUserProperties;

class WPSceneScriptHost {
public:
    enum class LayerProp
    {
        Origin = 0,
        Scale,
        Angles,
        Visible,
        Alpha,
        Color,
        Text,
        PointSize,
    };

    struct LayerInit {
        std::string          name;
        i32                  id { 0 };
        SceneNode*           node { nullptr };
        std::array<float, 3> origin { 0, 0, 0 };
        std::array<float, 3> scale { 1, 1, 1 };
        std::array<float, 3> angles { 0, 0, 0 }; // as stored in scene.json (radians)
        bool                 visible { true };
        float                alpha { 1.0f };
        std::array<float, 3> color { 1, 1, 1 };
        std::array<float, 2> size { 0, 0 }; // for cursor hit tests
        std::string          text;
        std::shared_ptr<std::string> textTarget; // set for text layers the renderer draws
        std::shared_ptr<float>       pointsizeTarget;
    };

    WPSceneScriptHost();
    ~WPSceneScriptHost();
    WPSceneScriptHost(const WPSceneScriptHost&)            = delete;
    WPSceneScriptHost& operator=(const WPSceneScriptHost&) = delete;

    // Registration (scene load)
    i32  AddLayer(const LayerInit&);
    void AddLayerScript(i32 layer, LayerProp prop, const nlohmann::json& property,
                        const WPUserProperties& props);
    // Mural: a scripted and/or animated property that isn't a layer's own (a light's colour or
    // intensity, a model's animation-layer blend or visibility, the scene's ambient colour).
    // The sink gets the value every frame (n components; booleans as 0/1).
    enum class ChannelKind
    {
        Num,
        Vec3,
        Bool
    };
    using ChannelSink = std::function<void(const double* v, int n)>;
    // a model's animation layers, for thisLayer.getAnimationLayer(): call(index, op, arg) with
    // op 0 getFrame, 1 setFrame, 2/3 get/set rate, 4/5 blend, 6/7 visible, 8 play, 9 pause,
    // 10 stop, 11 isPlaying, 12 frameCount, 13 fps
    struct AnimLayerApi {
        std::vector<std::string>                       names;
        std::function<double(int idx, int op, double)> call;
    };
    void SetAnimLayers(i32 layer, AnimLayerApi api);
    // hidden, drawable layers that thisScene.createLayer(path) hands out
    void AddLayerPool(const std::string& path, std::vector<i32> layers);
    // fonts scripts gave text layers (layer index → asset path)
    std::map<i32, std::string> FontOverrides() const;
    void AddChannel(i32 layer, const std::string& key, const nlohmann::json& property,
                    ChannelKind kind, ChannelSink sink, const WPUserProperties& props,
                    const std::string& owner = {});
    void AddUniformScript(SceneNode* node, i32 layer, const std::string& uniform,
                          const nlohmann::json& property, const WPUserProperties& props);
    void SetUserProperties(const nlohmann::json& all);
    i32  FindLayerById(i32 id) const;
    bool HasScripts() const;

    // Compiles every script, runs init() and applyUserProperties(). Returns false if the
    // engine itself could not start (individual broken scripts are only disabled).
    bool Start(std::array<float, 2> ortho);
    // Runs the update() of text and point size scripts once (before text layers are built)
    void PrimeText();

    // Per frame (render thread). `audio` holds left/right spectra at 16, 32 and 64 bands
    // (or is null when nothing is listening).
    struct Audio {
        const float* left16;
        const float* right16;
        const float* left32;
        const float* right32;
        const float* left64;
        const float* right64;
    };
    // `cursorWorld` is the cursor on the scene's z=0 plane (null when the scene gets no mouse)
    void Update(double frametime, double runtime, std::array<float, 2> mouse01,
                std::array<float, 2> screen, const Audio* audio = nullptr,
                const std::array<double, 2>* cursorWorld = nullptr);
    // Mural: the 3D camera scripts see (thisScene.getCameraTransforms) and the one they set
    // (eye, center, up)
    void SetCamera(const std::array<double, 9>&);
    bool TakeCameraOverride(std::array<double, 9>&);
    // A click at 0..1 screen coordinates (process-wide, delivered on the next Update)
    static void QueueClick(float x, float y);
    // Set by the host app when the desktop forwards the mouse (off by default in Mural)
    static void SetMouseEnabled(bool);
    static bool MouseEnabled();
    // True once a script asked for audio buffers (engine.registerAudioBuffers)
    bool WantsAudio() const;

    // What the system media player is doing (from MPRIS), as JSON:
    // {"state": "playing"|"paused"|"stopped", "title", "artist", "album", "albumArtist",
    //  "genres": [...], "position": s, "duration": s}. Process-wide: scripts receive
    // mediaPlaybackChanged / mediaPropertiesChanged / mediaTimelineChanged / mediaStatusChanged.
    static void SetMedia(const std::string& json);

    // Scripted shader constants of a node for this frame (name, values)
    using UniformList = std::vector<std::pair<std::string, std::vector<float>>>;
    const UniformList* UniformsFor(SceneNode*) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace wallpaper
