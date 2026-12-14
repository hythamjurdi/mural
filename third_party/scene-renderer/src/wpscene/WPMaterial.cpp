#include "Utils/Logging.h"
#include "WPMaterial.h"
#include "WPUserProperties.hpp"

using namespace wallpaper::wpscene;

namespace
{
// "usershadervalues" maps a project.json user property to a shader constant:
//   { "flagcolor1": "color2" }  ->  constantshadervalues["color2"] = <flagcolor1 value>
// Applied after constantshadervalues so the user's choice wins over the material default.
void ApplyUserShaderValues(const nlohmann::json&                                json,
                           std::unordered_map<std::string, std::vector<float>>& out) {
    using wallpaper::g_currentUserProperties;
    if (! json.contains("usershadervalues") || ! json.at("usershadervalues").is_object() ||
        g_currentUserProperties == nullptr)
        return;
    for (const auto& jU : json.at("usershadervalues").items()) {
        if (! jU.value().is_string()) continue;
        auto prop = g_currentUserProperties->GetProperty(jU.key());
        if (! prop.has_value()) continue;

        std::vector<float> value;
        if (prop->is_boolean()) {
            value = { prop->get<bool>() ? 1.0f : 0.0f };
        } else if (prop->is_number() || prop->is_string()) {
            if (! GET_JSON_VALUE(*prop, value)) continue;
        } else {
            continue;
        }
        out[jU.value().get<std::string>()] = value;
    }
}
} // namespace

bool WPMaterialPassBindItem::FromJson(const nlohmann::json& json) {
    GET_JSON_NAME_VALUE(json, "name", name);
    GET_JSON_NAME_VALUE(json, "index", index);
    return true;
}

void WPMaterialPass::Update(const WPMaterialPass& p) {
    for (const auto& el : p.constantshaderscripts) constantshaderscripts[el.first] = el.second;
    int32_t i = -1;
    for (const auto& el : p.textures) {
        i++;
        if (p.textures.size() > textures.size()) textures.resize(p.textures.size());
        if (! el.empty()) {
            textures[i] = el;
        }
    }
    for (const auto& el : p.constantshadervalues) {
        constantshadervalues[el.first] = el.second;
    }
    for (const auto& el : p.combos) {
        combos[el.first] = el.second;
    }
}

void WPMaterial::MergePass(const WPMaterialPass& p) {
    for (const auto& el : p.constantshaderscripts) constantshaderscripts[el.first] = el.second;
    for (const auto& el : p.constantshadervalues) constantshaderscripts.erase(el.first);
    for (const auto& el : p.constantshaderscripts) constantshaderscripts[el.first] = el.second;
    int32_t i = -1;
    for (const auto& el : p.textures) {
        i++;
        if (p.textures.size() > textures.size()) textures.resize(p.textures.size());
        if (! el.empty()) {
            textures[i] = el;
        }
    }
    for (const auto& el : p.constantshadervalues) {
        constantshadervalues[el.first] = el.second;
    }
    for (const auto& el : p.combos) {
        combos[el.first] = el.second;
    }
}

bool WPMaterialPass::FromJson(const nlohmann::json& json) {
    if (json.contains("textures")) {
        for (const auto& jT : json.at("textures")) {
            std::string tex;
            if (! jT.is_null()) GET_JSON_VALUE(jT, tex);
            textures.push_back(tex);
        }
    }
    // Mural: a slot bound to one of WE's system textures (album art of the playing media)
    if (auto ut = json.find("usertextures"); ut != json.end() && ut->is_array()) {
        for (std::size_t i = 0; i < ut->size(); i++) {
            const auto& u = ut->at(i);
            if (! u.is_object() || u.value("type", std::string()) != "system") continue;
            const std::string name = u.value("name", std::string());
            if (name != "$mediaThumbnail" && name != "$mediaPreviousThumbnail") continue;
            if (textures.size() <= i) textures.resize(i + 1);
            textures[i] = name;
        }
    }
    if (json.contains("constantshadervalues")) {
        for (const auto& jC : json.at("constantshadervalues").items()) {
            std::string        name;
            std::vector<float> value;
            GET_JSON_VALUE(jC.key(), name);
            GET_JSON_VALUE(jC.value(), value);
            constantshadervalues[name] = value;
            if (jC.value().is_object() &&
                (jC.value().contains("script") || jC.value().contains("animation")))
                constantshaderscripts[name] = jC.value();
        }
    }
    ApplyUserShaderValues(json, constantshadervalues);
    if (json.contains("combos")) {
        for (const auto& jC : json.at("combos").items()) {
            std::string name;
            int32_t     value;
            GET_JSON_VALUE(jC.key(), name);
            GET_JSON_VALUE(jC.value(), value);
            combos[name] = value;
        }
    }
    GET_JSON_NAME_VALUE_NOWARN(json, "target", target);
    if (json.contains("bind")) {
        for (const auto& jB : json.at("bind")) {
            WPMaterialPassBindItem bindItem;
            bindItem.FromJson(jB);
            bind.push_back(bindItem);
        }
    }
    return true;
}

bool WPMaterial::FromJson(const nlohmann::json& json) {
    if (! json.contains("passes") || json.at("passes").size() == 0) {
        LOG_ERROR("material no data");
        return false;
    }
    const auto jContent = json.at("passes").at(0);
    if (! jContent.contains("shader")) {
        LOG_ERROR("material no shader");
        return false;
    }
    GET_JSON_NAME_VALUE(jContent, "blending", blending);
    GET_JSON_NAME_VALUE(jContent, "cullmode", cullmode);
    GET_JSON_NAME_VALUE(jContent, "depthtest", depthtest);
    GET_JSON_NAME_VALUE(jContent, "depthwrite", depthwrite);
    GET_JSON_NAME_VALUE(jContent, "shader", shader);
    if (jContent.contains("textures")) {
        for (const auto& jT : jContent.at("textures")) {
            std::string tex;
            if (! jT.is_null()) GET_JSON_VALUE(jT, tex);
            textures.push_back(tex);
        }
    }
    if (jContent.contains("constantshadervalues")) {
        for (const auto& jC : jContent.at("constantshadervalues").items()) {
            std::string        name;
            std::vector<float> value;
            GET_JSON_VALUE(jC.key(), name);
            GET_JSON_VALUE(jC.value(), value);
            constantshadervalues[name] = value;
        }
    }
    ApplyUserShaderValues(jContent, constantshadervalues);
    if (jContent.contains("combos")) {
        for (const auto& jC : jContent.at("combos").items()) {
            std::string name;
            int32_t     value;
            GET_JSON_VALUE(jC.key(), name);
            GET_JSON_VALUE(jC.value(), value);
            combos[name] = value;
        }
    }
    return true;
}