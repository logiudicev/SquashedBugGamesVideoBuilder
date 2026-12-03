#include "graphics/TextRaster.hpp"

#include "core/PathText.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MULTIPLE_MASTERS_H
#include FT_STROKER_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace tbr::graphics {
namespace {

struct PlacedGlyph {
    unsigned index;
    float x;  ///< Pen position in pixels from the line's left edge.
    float y;  ///< Vertical shaping offset in pixels, positive up.
};

struct Line {
    std::vector<PlacedGlyph> glyphs;
    float width = 0;
};

/// Three box blurs approximate a Gaussian closely and cost little.
void boxBlur(std::vector<float>& data, std::vector<float>& scratch, int width, int height, int radius, bool vertical) {
    if (radius <= 0) return;
    const int length = vertical ? height : width;
    const int lines = vertical ? width : height;
    const int stride = vertical ? width : 1;
    const float norm = 1.0f / static_cast<float>(radius * 2 + 1);
    for (int line = 0; line < lines; ++line) {
        const std::size_t base = vertical ? static_cast<std::size_t>(line) : static_cast<std::size_t>(line) * width;
        float sum = 0;
        for (int i = -radius; i <= radius; ++i) {
            if (i >= 0 && i < length) sum += data[base + static_cast<std::size_t>(i) * stride];
        }
        for (int i = 0; i < length; ++i) {
            scratch[base + static_cast<std::size_t>(i) * stride] = sum * norm;
            const int leaving = i - radius, entering = i + radius + 1;
            if (leaving >= 0) sum -= data[base + static_cast<std::size_t>(leaving) * stride];
            if (entering < length) sum += data[base + static_cast<std::size_t>(entering) * stride];
        }
    }
    data.swap(scratch);
}

void gaussianBlur(std::vector<std::uint8_t>& mask, int width, int height, float sigma) {
    if (sigma <= 0.01f) return;
    // Box sizes for three passes that together match the requested sigma.
    const float ideal = std::sqrt(12.0f * sigma * sigma / 3.0f + 1.0f);
    int lower = static_cast<int>(std::floor(ideal));
    if (lower % 2 == 0) --lower;
    lower = std::max(lower, 1);
    const int upper = lower + 2;
    const float m = (12.0f * sigma * sigma - 3.0f * static_cast<float>(lower * lower) - 12.0f * static_cast<float>(lower) - 9.0f) /
                    (-4.0f * static_cast<float>(lower) - 4.0f);
    const int lowerPasses = std::clamp(static_cast<int>(std::lround(m)), 0, 3);

    std::vector<float> data(mask.begin(), mask.end()), scratch(mask.size());
    for (int pass = 0; pass < 3; ++pass) {
        const int radius = ((pass < lowerPasses ? lower : upper) - 1) / 2;
        boxBlur(data, scratch, width, height, radius, false);
        boxBlur(data, scratch, width, height, radius, true);
    }
    for (std::size_t i = 0; i < mask.size(); ++i) {
        mask[i] = static_cast<std::uint8_t>(std::clamp(std::lround(data[i]), 0L, 255L));
    }
}

/// Draws a FreeType bitmap glyph into a mask, keeping the larger coverage
/// where shapes overlap.
void blitMax(std::vector<std::uint8_t>& mask, int width, int height, const FT_BitmapGlyph glyph, int baselineY) {
    const FT_Bitmap& bitmap = glyph->bitmap;
    if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) return;
    for (unsigned row = 0; row < bitmap.rows; ++row) {
        const int y = baselineY - glyph->top + static_cast<int>(row);
        if (y < 0 || y >= height) continue;
        const unsigned char* source = bitmap.buffer + static_cast<std::ptrdiff_t>(row) * bitmap.pitch;
        for (unsigned column = 0; column < bitmap.width; ++column) {
            const int x = glyph->left + static_cast<int>(column);
            if (x < 0 || x >= width) continue;
            std::uint8_t& target = mask[static_cast<std::size_t>(y) * width + x];
            target = std::max(target, source[column]);
        }
    }
}

}  // namespace

struct TextRasterizer::Impl {
    struct Font {
        FT_Face face = nullptr;
        hb_font_t* shaper = nullptr;
    };

    FT_Library library = nullptr;
    FT_Stroker stroker = nullptr;
    std::map<std::pair<std::string, int>, Font> fonts;

    ~Impl() {
        for (auto& [key, font] : fonts) {
            hb_font_destroy(font.shaper);
            FT_Done_Face(font.face);
        }
        if (stroker) FT_Stroker_Done(stroker);
        if (library) FT_Done_FreeType(library);
    }

    Font* font(const TextStyle& style, std::string& error) {
        const std::string path = pathToUtf8(style.font);
        if (style.font.empty()) {
            error = "no font is set";
            return nullptr;
        }
        if (!(style.size >= 1.0f && style.size <= 4096.0f)) {
            error = "the text size must be between 1 and 4096 pixels";
            return nullptr;
        }
        auto [it, inserted] = fonts.try_emplace({path, style.weight});
        Font& entry = it->second;
        if (inserted) {
            if (FT_New_Face(library, path.c_str(), 0, &entry.face) != 0) {
                fonts.erase(it);
                error = "cannot load the font " + path;
                return nullptr;
            }
            if (!FT_IS_SCALABLE(entry.face)) {
                FT_Done_Face(entry.face);
                fonts.erase(it);
                error = path + " is a bitmap font; an outline font (TTF or OTF) is needed";
                return nullptr;
            }
            if (style.weight > 0) {
                FT_MM_Var* axes = nullptr;
                if (FT_Get_MM_Var(entry.face, &axes) == 0 && axes) {
                    std::vector<FT_Fixed> coordinates(axes->num_axis);
                    for (FT_UInt i = 0; i < axes->num_axis; ++i) {
                        const FT_Var_Axis& axis = axes->axis[i];
                        coordinates[i] = axis.def;
                        if (axis.tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
                            coordinates[i] = std::clamp(static_cast<FT_Fixed>(style.weight) * 65536, axis.minimum,
                                                        axis.maximum);
                        }
                    }
                    FT_Set_Var_Design_Coordinates(entry.face, axes->num_axis, coordinates.data());
                    FT_Done_MM_Var(library, axes);
                }
            }
            entry.shaper = hb_ft_font_create_referenced(entry.face);
            hb_ft_font_set_load_flags(entry.shaper, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP);
        }
        // 72 dpi makes one point one pixel, so the size is in pixels per em.
        if (FT_Set_Char_Size(entry.face, 0, static_cast<FT_F26Dot6>(std::lround(style.size * 64.0f)), 72, 72) != 0) {
            error = "the font " + path + " cannot be set to this size";
            return nullptr;
        }
        hb_ft_font_changed(entry.shaper);
        return &entry;
    }

    Line shape(Font& font, std::string_view text, const TextStyle& style, int& missing) {
        Line line;
        hb_buffer_t* buffer = hb_buffer_create();
        hb_buffer_add_utf8(buffer, text.data(), static_cast<int>(text.size()), 0, static_cast<int>(text.size()));
        hb_buffer_guess_segment_properties(buffer);
        hb_shape(font.shaper, buffer, nullptr, 0);
        unsigned count = 0;
        const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
        const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
        const float tracking = style.tracking / 1000.0f * style.size;
        float pen = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (infos[i].codepoint == 0) ++missing;
            line.glyphs.push_back({infos[i].codepoint, pen + static_cast<float>(positions[i].x_offset) / 64.0f,
                                   static_cast<float>(positions[i].y_offset) / 64.0f});
            pen += static_cast<float>(positions[i].x_advance) / 64.0f;
            if (i + 1 < count) pen += tracking;
        }
        line.width = pen;
        hb_buffer_destroy(buffer);
        return line;
    }
};

TextRasterizer::TextRasterizer() : impl_(std::make_unique<Impl>()) {
    FT_Init_FreeType(&impl_->library);
    if (impl_->library) FT_Stroker_New(impl_->library, &impl_->stroker);
}

TextRasterizer::~TextRasterizer() = default;

float TextRasterizer::measure(std::string_view line, const TextStyle& style, std::string& error) {
    Impl::Font* font = impl_->font(style, error);
    if (!font) return 0;
    int missing = 0;
    return impl_->shape(*font, line, style, missing).width;
}

TextBitmap TextRasterizer::rasterize(std::string_view text, const TextStyle& style, std::string& error) {
    TextBitmap out;
    if (!impl_->library || !impl_->stroker) {
        error = "FreeType could not be started";
        return out;
    }
    Impl::Font* font = impl_->font(style, error);
    if (!font) return out;

    std::vector<Line> lines;
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        lines.push_back(impl_->shape(*font, text.substr(start, end - start), style, out.missingGlyphs));
        start = end + 1;
    }

    const FT_Size_Metrics& metrics = font->face->size->metrics;
    const float ascent = static_cast<float>(metrics.ascender) / 64.0f;
    const float descent = -static_cast<float>(metrics.descender) / 64.0f;
    const float lineHeight = static_cast<float>(metrics.height) / 64.0f * style.lineSpacing;
    for (const Line& line : lines) out.blockWidth = std::max(out.blockWidth, line.width);
    out.blockHeight = ascent + descent + lineHeight * static_cast<float>(lines.size() - 1);
    out.firstBaseline = ascent;

    const float outline = std::max(style.outline, 0.0f);
    const float blur = std::max(style.shadowBlur, 0.0f);
    const bool hasShadow = blur > 0.0f || style.shadowOffsetX != 0.0f || style.shadowOffsetY != 0.0f;
    // Room for the outline, the shadow's reach (three sigma), and letters
    // that overhang their advance box (italics, swashes, accents).
    const float shadowReach = hasShadow ? blur * 1.5f + std::max(std::fabs(style.shadowOffsetX), std::fabs(style.shadowOffsetY)) : 0.0f;
    const int pad = static_cast<int>(std::ceil(outline + shadowReach + style.size * 0.25f)) + 2;
    out.width = static_cast<int>(std::ceil(out.blockWidth)) + pad * 2;
    out.height = static_cast<int>(std::ceil(out.blockHeight)) + pad * 2;
    out.offsetX = -pad;
    out.offsetY = -pad;
    const std::size_t size = static_cast<std::size_t>(out.width) * out.height;
    out.fill.assign(size, 0);
    out.outline.assign(size, 0);
    out.shadow.assign(size, 0);

    if (outline > 0.0f) {
        FT_Stroker_Set(impl_->stroker, static_cast<FT_Fixed>(std::lround(outline * 64.0f)), FT_STROKER_LINECAP_ROUND,
                       FT_STROKER_LINEJOIN_ROUND, 0);
    }

    for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const Line& line = lines[lineIndex];
        float left = 0;
        if (style.align == TextAlign::Center) left = (out.blockWidth - line.width) * 0.5f;
        if (style.align == TextAlign::Right) left = out.blockWidth - line.width;
        // Baselines sit on whole pixel rows so horizontal strokes stay crisp.
        const int baseline = pad + static_cast<int>(std::lround(ascent + lineHeight * static_cast<float>(lineIndex)));

        for (const PlacedGlyph& placed : line.glyphs) {
            if (FT_Load_Glyph(font->face, placed.index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) continue;
            if (font->face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) continue;
            FT_Glyph glyph = nullptr;
            if (FT_Get_Glyph(font->face->glyph, &glyph) != 0) continue;

            // Sub-pixel horizontal position keeps letter spacing exact at any size.
            FT_Vector origin;
            origin.x = static_cast<FT_Pos>(std::lround((static_cast<float>(pad) + left + placed.x) * 64.0f));
            origin.y = static_cast<FT_Pos>(std::lround(placed.y * 64.0f));

            if (outline > 0.0f) {
                FT_Glyph stroked = nullptr;
                if (FT_Glyph_Copy(glyph, &stroked) == 0) {
                    if (FT_Glyph_Stroke(&stroked, impl_->stroker, 1) == 0 &&
                        FT_Glyph_To_Bitmap(&stroked, FT_RENDER_MODE_NORMAL, &origin, 1) == 0) {
                        blitMax(out.outline, out.width, out.height, reinterpret_cast<FT_BitmapGlyph>(stroked), baseline);
                    }
                    FT_Done_Glyph(stroked);
                }
            }
            if (FT_Glyph_To_Bitmap(&glyph, FT_RENDER_MODE_NORMAL, &origin, 1) == 0) {
                blitMax(out.fill, out.width, out.height, reinterpret_cast<FT_BitmapGlyph>(glyph), baseline);
            }
            FT_Done_Glyph(glyph);
        }
    }

    if (outline > 0.0f) {
        // The stroke is a ring around each edge; with the fill it becomes the
        // letter grown by the outline thickness.
        for (std::size_t i = 0; i < size; ++i) out.outline[i] = std::max(out.outline[i], out.fill[i]);
    }
    if (hasShadow) {
        const std::vector<std::uint8_t>& base = outline > 0.0f ? out.outline : out.fill;
        const int dx = static_cast<int>(std::lround(style.shadowOffsetX));
        const int dy = static_cast<int>(std::lround(style.shadowOffsetY));
        for (int y = 0; y < out.height; ++y) {
            const int sy = y - dy;
            if (sy < 0 || sy >= out.height) continue;
            for (int x = 0; x < out.width; ++x) {
                const int sx = x - dx;
                if (sx < 0 || sx >= out.width) continue;
                out.shadow[static_cast<std::size_t>(y) * out.width + x] = base[static_cast<std::size_t>(sy) * out.width + sx];
            }
        }
        gaussianBlur(out.shadow, out.width, out.height, blur * 0.5f);
    }
    return out;
}

}  // namespace tbr::graphics
