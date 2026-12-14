#pragma once

#include <functional>
#include <memory>

#include <nlohmann/json_fwd.hpp>

namespace wallpaper
{
class SceneNode;
class SceneShader;
class WPTexImageParser;
struct WPTextScript;

namespace fs
{
class VFS;
}

// `pointsize` (optional, Mural): a size a scene script may change at runtime
// Mural: a font a scene script chose for a text layer (layer.font = ...), used instead of the
// layer's own when its text is built
void SetSceneTextFont(const nlohmann::json* object, const std::string& font);
void ClearSceneTextFonts();

std::function<void()> AddSceneText(SceneNode&, const nlohmann::json&, WPTextScript, fs::VFS&,
                                   WPTexImageParser&, std::shared_ptr<SceneShader>&,
                                   std::shared_ptr<float> pointsize = nullptr);
} // namespace wallpaper
