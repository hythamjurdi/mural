#include <mutex>
#include <variant>
#include "WPSceneText.hpp"

#include "Fs/VFS.h"
#include "Scene/SceneNode.h"
#include "SpecTexs.hpp"
#include "Utils/Logging.h"
#include "Vulkan/ShaderComp.hpp"
#include "WPJson.hpp"
#include "WPSceneScript.hpp"
#include "WPTexImageParser.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <limits>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

using namespace wallpaper;

namespace
{
// Mural: Wallpaper Engine lays text out at 240 DPI (a 128 pt clock fills a 2695 px box, a
// 36 pt day name a 596 px one). 96 DPI drew every text layer about 2.5x too small.
constexpr float kPixelsPerPoint = 240.0f / 72.0f;
constexpr int   atlas_width      = 1024;
constexpr int   atlas_max_height = 2048;
constexpr usize max_glyphs       = (std::numeric_limits<uint16_t>::max() + 1u) / 4;

std::u32string Codepoints(std::string_view text) {
    // Scene JSON strings have already passed UTF-8 validation.
    std::u32string result;
    for (const unsigned char byte : text) {
        if (byte < 0x80)
            result.push_back(byte);
        else if (byte < 0xc0)
            result.back() = (result.back() << 6) | (byte & 0x3f);
        else if (byte < 0xe0)
            result.push_back(byte & 0x1f);
        else if (byte < 0xf0)
            result.push_back(byte & 0x0f);
        else
            result.push_back(byte & 0x07);
    }
    return result;
}

struct Glyph {
    float advance;
    float left;
    float top;
    float width;
    float height;
    float x;
    float y;
};

struct TextLayout {
    std::unordered_map<char32_t, Glyph> glyphs;
    float                               line_height;
    float                               ascent;
    float                               glyph_scale;
    float                               atlas_height;
};

std::shared_ptr<Image> GenerateAtlas(FT_Face face, std::u32string glyphs, TextLayout& layout) {
    glyphs += U"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz -";
    std::sort(glyphs.begin(), glyphs.end());
    glyphs.erase(std::unique(glyphs.begin(), glyphs.end()), glyphs.end());
    std::vector<uint8_t> pixels(atlas_width);
    int                  x = 1, y = 1, row_height = 0;
    for (const auto codepoint : glyphs) {
        if (codepoint == '\n' ||
            FT_Load_Char(face, codepoint, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP)) {
            continue;
        }
        const auto& slot   = *face->glyph;
        const auto& bitmap = slot.bitmap;
        if (bitmap.width >= atlas_width - 2 || bitmap.rows >= atlas_max_height - 2) continue;
        const auto width  = static_cast<int>(bitmap.width);
        const auto height = static_cast<int>(bitmap.rows);
        if (x + width + 1 >= atlas_width) {
            x = 1;
            y += row_height + 2;
            row_height = 0;
        }
        if (y + height + 1 >= atlas_max_height) break;
        if (width > 0 && height > 0) {
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) continue;
            const auto required = static_cast<usize>(y + height + 1) * atlas_width;
            if (pixels.size() < required) pixels.resize(required);
            for (int row = 0; row < height; ++row) {
                std::memcpy(pixels.data() + (y + row) * atlas_width + x,
                            bitmap.buffer + static_cast<isize>(row) * bitmap.pitch,
                            static_cast<usize>(width));
            }
            row_height = std::max(row_height, height);
        }
        layout.glyphs.emplace(codepoint,
                              Glyph { static_cast<float>(slot.advance.x) / 64.0f,
                                      static_cast<float>(slot.bitmap_left),
                                      static_cast<float>(slot.bitmap_top),
                                      static_cast<float>(width),
                                      static_cast<float>(height),
                                      static_cast<float>(x),
                                      static_cast<float>(y) });
        x += width + 2;
    }
    if (pixels.size() == atlas_width) return nullptr;

    auto       image    = std::make_shared<Image>();
    const auto height   = static_cast<i32>(pixels.size() / atlas_width);
    layout.atlas_height = static_cast<float>(height);
    const std::string_view data(reinterpret_cast<const char*>(pixels.data()), pixels.size());
    image->key          = "wekde-text/" + std::to_string(std::hash<std::string_view> {}(data));
    image->header.width = image->header.mapWidth = atlas_width;
    image->header.height = image->header.mapHeight = height;
    image->header.count                            = 1;
    image->header.format                           = TextureFormat::R8;
    image->header.sample                           = { TextureWrap::CLAMP_TO_EDGE,
                                                       TextureWrap::CLAMP_TO_EDGE,
                                                       TextureFilter::LINEAR,
                                                       TextureFilter::LINEAR };
    auto& slot                                     = image->slots.emplace_back();
    slot.width                                     = atlas_width;
    slot.height                                    = height;
    auto& mip                                      = slot.mipmaps.emplace_back();
    mip.width                                      = atlas_width;
    mip.height                                     = height;
    mip.size                                       = static_cast<isize>(pixels.size());
    mip.data = ImageDataPtr(new uint8_t[pixels.size()], std::default_delete<uint8_t[]>());
    std::copy(pixels.begin(), pixels.end(), mip.data.get());
    return image;
}

std::shared_ptr<SceneShader> CompileTextShader() {
    const vulkan::ShaderCompUnit units[] {
        { EShLangVertex, R"(#version 450
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_TexCoord;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 tint;
layout(set = 0, binding = 0, std140) uniform TextUniforms {
    mat4 g_ModelViewProjectionMatrix;
    vec4 g_Color4;
};
void main() {
    gl_Position = g_ModelViewProjectionMatrix * vec4(a_Position, 1.0);
    uv = a_TexCoord;
    tint = g_Color4;
}
)" },
        { EShLangFragment, R"(#version 450
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 1) uniform sampler2D g_Texture0;
void main() {
    color = vec4(tint.rgb, tint.a * texture(g_Texture0, uv).r);
}
)" },
    };
    std::vector<vulkan::Uni_ShaderSpv> spvs(std::size(units));
    if (! vulkan::CompileAndLinkShaderUnits(
            units, { .client_ver = glslang::EShTargetVulkan_1_1 }, spvs)) {
        return nullptr;
    }
    auto shader  = std::make_shared<SceneShader>();
    shader->name = "wekde-text";
    for (auto& spv : spvs) shader->codes.push_back(std::move(spv->spirv));
    return shader;
}

std::shared_ptr<SceneMesh> CreateMesh(usize capacity) {
    auto mesh = std::make_shared<SceneMesh>(true);
    mesh->AddVertexArray(SceneVertexArray({ { WE_IN_POSITION.data(), VertexType::FLOAT3, false },
                                            { WE_IN_TEXCOORD.data(), VertexType::FLOAT2, false } },
                                          capacity * 4));
    SceneIndexArray indices(capacity);
    for (usize i = 0; i < capacity; ++i) {
        const auto                    first = static_cast<uint16_t>(i * 4);
        const std::array<uint16_t, 6> quad { first,
                                             static_cast<uint16_t>(first + 1),
                                             static_cast<uint16_t>(first + 2),
                                             static_cast<uint16_t>(first + 2),
                                             static_cast<uint16_t>(first + 1),
                                             static_cast<uint16_t>(first + 3) };
        indices.AssignHalf(i * 6, quad);
    }
    indices.SetRenderDataCount(0);
    mesh->AddIndexArray(std::move(indices));
    return mesh;
}

// Mural: WE's text box. "limitwidth"/"maxwidth" fix the box width (words wrap inside it),
// "limitrows"/"maxrows" keep the first rows ("limituseellipsis" ends a cut row with "..."),
// and "horizontalalign" says which end of each row sits on the layer's origin. Centred rows
// are as before. (A media player's left-aligned song title was centred over the album art
// instead of starting beside it, and ran off the screen.)
struct TextBoxOptions {
    int   halign { 0 }; // -1 left, 0 centre, 1 right
    int   valign { 0 }; // -1 top, 0 centre, 1 bottom
    int   anchor_h { 0 }, anchor_v { 0 };
    bool  limit_width { false };
    float max_width { 0 };
    bool  limit_rows { false };
    int   max_rows { 0 };
    bool  ellipsis { false };
};

TextBoxOptions ReadTextBoxOptions(const nlohmann::json& o) {
    TextBoxOptions t;
    auto str = [&](const char* k) {
        auto it = o.find(k);
        if (it == o.end()) return std::string();
        if (it->is_string()) return it->get<std::string>();
        if (it->is_object() && it->contains("value") && it->at("value").is_string())
            return it->at("value").get<std::string>();
        return std::string();
    };
    auto num = [&](const char* k, double def) {
        auto it = o.find(k);
        if (it == o.end()) return def;
        if (it->is_number()) return it->get<double>();
        if (it->is_object() && it->contains("value") && it->at("value").is_number())
            return it->at("value").get<double>();
        return def;
    };
    auto flag = [&](const char* k) {
        auto it = o.find(k);
        if (it == o.end()) return false;
        if (it->is_boolean()) return it->get<bool>();
        if (it->is_object() && it->contains("value") && it->at("value").is_boolean())
            return it->at("value").get<bool>();
        return false;
    };
    const std::string h = str("horizontalalign"), v = str("verticalalign"), an = str("anchor");
    t.halign = h == "left" ? -1 : h == "right" ? 1 : 0;
    t.valign = v == "top" ? -1 : v == "bottom" ? 1 : 0;
    if (an.find("left") != std::string::npos) t.anchor_h = -1;
    if (an.find("right") != std::string::npos) t.anchor_h = 1;
    if (an.find("top") != std::string::npos) t.anchor_v = -1;
    if (an.find("bottom") != std::string::npos) t.anchor_v = 1;
    t.limit_width = flag("limitwidth");
    t.max_width   = (float)num("maxwidth", 0);
    if (t.max_width <= 0) t.limit_width = false;
    t.limit_rows = flag("limitrows");
    t.max_rows   = (int)num("maxrows", 0);
    if (t.max_rows <= 0) t.limit_rows = false;
    t.ellipsis = flag("limituseellipsis");
    return t;
}

float LineWidth(const TextLayout& layout, std::u32string_view line) {
    float width { 0 };
    for (const auto codepoint : line) {
        const auto glyph = layout.glyphs.find(codepoint);
        if (glyph != layout.glyphs.end()) width += glyph->second.advance * layout.glyph_scale;
    }
    return width;
}

void LayoutText(SceneMesh& mesh, const TextLayout& layout, std::u32string_view text,
                const TextBoxOptions& box = {}) {
    // rows: split on newlines, then wrap at word boundaries inside a limited width
    std::vector<std::u32string> rows;
    {
        std::u32string_view rest = text;
        while (true) {
            const auto     nl   = rest.find(U'\n');
            std::u32string line(rest.substr(0, nl));
            if (! box.limit_width || LineWidth(layout, line) <= box.max_width) {
                rows.push_back(std::move(line));
            } else {
                std::u32string cur;
                size_t         i = 0;
                while (i < line.size()) {
                    size_t j = i;
                    while (j < line.size() && line[j] != U' ') j++;
                    std::u32string word = line.substr(i, j - i);
                    std::u32string tryl = cur.empty() ? word : cur + U' ' + word;
                    if (! cur.empty() && LineWidth(layout, tryl) > box.max_width) {
                        rows.push_back(cur);
                        cur = word;
                    } else {
                        cur = tryl;
                    }
                    i = j < line.size() ? j + 1 : j;
                }
                rows.push_back(cur);
            }
            if (nl == rest.npos) break;
            rest.remove_prefix(nl + 1);
        }
    }
    bool cut = false;
    if (box.limit_rows && (int)rows.size() > box.max_rows) {
        rows.resize((size_t)box.max_rows);
        cut = true;
    }
    if (box.limit_width) {
        for (size_t r = 0; r < rows.size(); r++) {
            const bool last = r + 1 == rows.size();
            if (LineWidth(layout, rows[r]) <= box.max_width && ! (last && cut)) continue;
            if (! box.ellipsis) {
                while (! rows[r].empty() && LineWidth(layout, rows[r]) > box.max_width) rows[r].pop_back();
                continue;
            }
            const std::u32string dots = U"...";
            while (! rows[r].empty() && LineWidth(layout, rows[r] + dots) > box.max_width) rows[r].pop_back();
            while (! rows[r].empty() && rows[r].back() == U' ') rows[r].pop_back();
            rows[r] += dots;
        }
    }

    float box_w = 0;
    std::vector<float> widths;
    for (const auto& r : rows) {
        widths.push_back(LineWidth(layout, r));
        box_w = std::max(box_w, widths.back());
    }
    if (box.limit_width) box_w = box.max_width;
    const float line_h = layout.line_height * layout.glyph_scale;
    const float box_h  = (float)rows.size() * line_h;
    // the alignment says which edge of the text sits on the layer's origin (left-aligned text
    // starts there, right-aligned ends there); the width limit only wraps and cuts
    const float box_top = box.anchor_v < 0 ? 0.0f : box.anchor_v > 0 ? box_h : box_h * 0.5f;
    (void)box.valign;
    (void)box_w;

    std::vector<float> vertices;
    float baseline = box_top - layout.ascent * layout.glyph_scale;
    for (size_t r = 0; r < rows.size(); r++) {
        const auto& line  = rows[r];
        const float width = widths[r];
        const float cursor0 = box.halign < 0 ? 0.0f : box.halign > 0 ? -width : -width * 0.5f;
        float       cursor  = cursor0;
        for (const auto codepoint : line) {
            const auto entry = layout.glyphs.find(codepoint);
            if (entry == layout.glyphs.end()) continue;
            const auto& glyph = entry->second;
            if (glyph.width > 0 && glyph.height > 0) {
                const float left   = cursor + glyph.left * layout.glyph_scale;
                const float right  = left + glyph.width * layout.glyph_scale;
                const float top    = baseline + glyph.top * layout.glyph_scale;
                const float bottom = top - glyph.height * layout.glyph_scale;
                const float u = glyph.x / atlas_width, v = glyph.y / layout.atlas_height;
                const float u_end = (glyph.x + glyph.width) / atlas_width;
                const float v_end = (glyph.y + glyph.height) / layout.atlas_height;
                const float quad[] { left,  bottom, 0, u,     v_end, left,  top, 0, u,     v,
                                     right, bottom, 0, u_end, v_end, right, top, 0, u_end, v };
                vertices.insert(vertices.end(), std::begin(quad), std::end(quad));
            }
            cursor += glyph.advance * layout.glyph_scale;
        }
        baseline -= line_h;
    }
    mesh.GetVertexArray(0).SetVertexs(0, vertices);
    mesh.GetIndexArray(0).SetRenderDataCount(vertices.size() / 20 * 3);
    mesh.SetDirty();
}
} // namespace

namespace
{
std::mutex                                                 g_font_mutex;
std::unordered_map<const nlohmann::json*, std::string>     g_font_override;
} // namespace

void wallpaper::SetSceneTextFont(const nlohmann::json* object, const std::string& font) {
    std::lock_guard lk(g_font_mutex);
    if (font.empty()) g_font_override.erase(object);
    else g_font_override[object] = font;
}

void wallpaper::ClearSceneTextFonts() {
    std::lock_guard lk(g_font_mutex);
    g_font_override.clear();
}

std::function<void()> wallpaper::AddSceneText(SceneNode& node, const nlohmann::json& object,
                                              WPTextScript script, fs::VFS& vfs,
                                              WPTexImageParser&             textures,
                                              std::shared_ptr<SceneShader>& shader,
                                              std::shared_ptr<float>        dyn_pointsize) {
    bool visible { true };
    GET_JSON_NAME_VALUE_NOWARN(object, "visible", visible);
    if (! visible) return {};

    std::string font;
    float       point_size { 32.0f };
    GET_JSON_NAME_VALUE_NOWARN(object, "font", font);
    {
        std::lock_guard lk(g_font_mutex);
        if (auto it = g_font_override.find(&object); it != g_font_override.end()) font = it->second;
    }
    GET_JSON_NAME_VALUE_NOWARN(object, "pointsize", point_size);
    // Mural: {"value": N} / {"script": ..., "value": N} forms, and a script-driven size
    if (auto it = object.find("pointsize"); it != object.end() && it->is_object() &&
                                            it->contains("value") && it->at("value").is_number())
        point_size = it->at("value").get<float>();
    if (dyn_pointsize && std::isfinite(*dyn_pointsize) && *dyn_pointsize > 0) point_size = *dyn_pointsize;
    if (! std::isfinite(point_size) || point_size <= 0) return {};
    const std::filesystem::path font_path(font);
    if (font.empty() || font.find('\0') != std::string::npos || font_path.is_absolute() ||
        std::any_of(font_path.begin(), font_path.end(), [](const auto& part) {
            return part == "..";
        })) {
        LOG_ERROR("invalid scene text font path");
        return {};
    }

    FT_Library library { nullptr };
    if (FT_Init_FreeType(&library)) return {};
    const std::unique_ptr<std::remove_pointer_t<FT_Library>, decltype(&FT_Done_FreeType)> free_type(
        library, FT_Done_FreeType);
    auto font_data = fs::GetFileContent(vfs, "/assets/" + font);
    if (font_data.empty()) {
        // Windows file names ignore case: try the file name in lower case, then capitalised
        const auto slash = font.find_last_of('/');
        std::string dir  = slash == std::string::npos ? std::string() : font.substr(0, slash + 1);
        std::string name = slash == std::string::npos ? font : font.substr(slash + 1);
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        std::string cap = lower;
        if (! cap.empty()) cap[0] = (char)::toupper(cap[0]);
        for (const auto& alt : { lower, cap }) {
            font_data = fs::GetFileContent(vfs, "/assets/" + dir + alt);
            if (! font_data.empty()) break;
        }
    }
    FT_Face    raw_face { nullptr };
    if (font_data.empty() || FT_New_Memory_Face(library,
                                                reinterpret_cast<const FT_Byte*>(font_data.data()),
                                                static_cast<FT_Long>(font_data.size()),
                                                0,
                                                &raw_face)) {
        LOG_ERROR("unable to load scene text font '%s'", font.c_str());
        return {};
    }
    const std::unique_ptr<std::remove_pointer_t<FT_Face>, decltype(&FT_Done_Face)> face(
        raw_face, FT_Done_Face);
    const float pixels = point_size * (kPixelsPerPoint);
    if (! std::isfinite(pixels)) return {};
    const auto raster_size = static_cast<FT_UInt>(std::round(std::clamp(pixels, 1.0f, 128.0f)));
    if (FT_Set_Pixel_Sizes(face.get(), 0, raster_size)) {
        LOG_ERROR("unable to load scene text font '%s'", font.c_str());
        return {};
    }

    auto       extra_glyphs = Codepoints(script.ExtraGlyphs());
    const auto capacity     = std::min(32 + 2 * extra_glyphs.size(), max_glyphs);
    TextLayout layout { {},
                        static_cast<float>(face->size->metrics.height) / 64.0f,
                        static_cast<float>(face->size->metrics.ascender) / 64.0f,
                        pixels / static_cast<float>(raster_size),
                        0 };
    auto       image = GenerateAtlas(face.get(), std::move(extra_glyphs), layout);
    if (! image) return {};
    if (! shader) shader = CompileTextShader();
    if (! shader) return {};

    std::array<float, 3> color { 1.0f, 1.0f, 1.0f };
    float                alpha { 1.0f }, brightness { 1.0f };
    GET_JSON_NAME_VALUE_NOWARN(object, "color", color);
    GET_JSON_NAME_VALUE_NOWARN(object, "alpha", alpha);
    GET_JSON_NAME_VALUE_NOWARN(object, "brightness", brightness);
    SceneMaterial material;
    material.name     = "wekde-text";
    material.blenmode = BlendMode::Translucent;
    material.textures.push_back(image->key);
    material.customShader.shader = shader;
    material.customShader.constValues["g_Color4"] =
        std::array { color[0] * brightness, color[1] * brightness, color[2] * brightness, alpha };

    textures.AddGeneratedImage(std::move(image));
    auto mesh = CreateMesh(capacity);
    mesh->AddMaterial(std::move(material));
    node.AddMesh(mesh);

    const TextBoxOptions box_opts = ReadTextBoxOptions(object);
    auto update = [mesh,
                   box_opts,
                   script = std::move(script),
                   layout = std::move(layout),
                   capacity,
                   raster_size,
                   dyn_pointsize,
                   last_pointsize = point_size,
                   last_second    = std::time_t(-1),
                   last_text      = std::string()]() mutable {
        const bool dynamic = std::holds_alternative<WPDynamicText>(script.format);
        bool       resized = false;
        if (dyn_pointsize && std::isfinite(*dyn_pointsize) && *dyn_pointsize > 0 &&
            *dyn_pointsize != last_pointsize) {
            last_pointsize     = *dyn_pointsize;
            layout.glyph_scale = last_pointsize * (kPixelsPerPoint) / static_cast<float>(raster_size);
            resized            = true;
        }
        const auto now = std::time(nullptr);
        // script-set text can change every frame; preset clocks only once a second
        if (! dynamic && ! resized && now == last_second) return;
        last_second = now;
        std::tm local_time {};
        if (! localtime_r(&now, &local_time)) return;
        auto text = script.Format(local_time);
        if (text == last_text && ! resized) return;
        last_text        = std::move(text);
        const auto chars = Codepoints(last_text);
        LayoutText(*mesh, layout, std::u32string_view(chars).substr(0, capacity), box_opts);
    };
    update();
    return update;
}
