#pragma once
// Mural: 3D model objects ({"model": "models/x/x.mdl", ...}) of Wallpaper Engine scenes.
#include "WPJson.hpp"
#include "WPPuppet.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <string>
#include <vector>

namespace wallpaper
{
namespace wpscene
{

class WPModelObject {
public:
    bool FromJson(const nlohmann::json& json) {
        GET_JSON_NAME_VALUE(json, "model", model);
        GET_JSON_NAME_VALUE_NOWARN(json, "name", name);
        GET_JSON_NAME_VALUE_NOWARN(json, "id", id);
        GET_JSON_NAME_VALUE_NOWARN(json, "origin", origin);
        GET_JSON_NAME_VALUE_NOWARN(json, "angles", angles);
        GET_JSON_NAME_VALUE_NOWARN(json, "scale", scale);
        GET_JSON_NAME_VALUE_NOWARN(json, "visible", visible);
        GET_JSON_NAME_VALUE_NOWARN(json, "attachment", attachment);
        GET_JSON_NAME_VALUE_NOWARN(json, "color", color);
        GET_JSON_NAME_VALUE_NOWARN(json, "alpha", alpha);
        if (json.contains("animationlayers") && json.at("animationlayers").is_array()) {
            for (const auto& jLayer : json.at("animationlayers")) {
                WPPuppetLayer::AnimationLayer layer;
                GET_JSON_NAME_VALUE_NOWARN(jLayer, "animation", layer.id);
                GET_JSON_NAME_VALUE_NOWARN(jLayer, "blend", layer.blend);
                GET_JSON_NAME_VALUE_NOWARN(jLayer, "rate", layer.rate);
                GET_JSON_NAME_VALUE_NOWARN(jLayer, "visible", layer.visible);
                GET_JSON_NAME_VALUE_NOWARN(jLayer, "additive", layer.additive);
                animation_layers.push_back(layer);
            }
        }
        return ! model.empty();
    }

    int32_t                                    id { 0 };
    std::string                                name;
    std::string                                model;
    std::string                                attachment;
    std::array<float, 3>                       origin { 0.0f, 0.0f, 0.0f };
    std::array<float, 3>                       scale { 1.0f, 1.0f, 1.0f };
    std::array<float, 3>                       angles { 0.0f, 0.0f, 0.0f };
    std::array<float, 3>                       color { 1.0f, 1.0f, 1.0f };
    float                                      alpha { 1.0f };
    bool                                       visible { true };
    std::vector<WPPuppetLayer::AnimationLayer> animation_layers;
};

} // namespace wpscene
} // namespace wallpaper
