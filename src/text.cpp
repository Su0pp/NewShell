#include "text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <strings.h>

namespace {

PangoFontDescription* describe(const TextStyle& style, float scale) {
    PangoFontDescription* font = pango_font_description_new();
    pango_font_description_set_family(font, style.family);
    pango_font_description_set_weight(font, static_cast<PangoWeight>(style.weight));
    // Absolute size in real pixels, so text is rendered sharp at every scale.
    pango_font_description_set_absolute_size(font, style.size * scale * PANGO_SCALE);
    return font;
}

}  // namespace

TextRasterizer::TextRasterizer() {
    context_ = pango_font_map_create_context(pango_cairo_font_map_get_default());

    cairo_font_options_t* options = cairo_font_options_create();
    // Grayscale: subpixel antialiasing does not work on transparent surfaces.
    cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_SLIGHT);
    cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
    pango_cairo_context_set_font_options(context_, options);
    cairo_font_options_destroy(options);
}

TextRasterizer::~TextRasterizer() { g_object_unref(context_); }

void TextRasterizer::checkFont(const char* family) const {
    PangoFontDescription* wanted = pango_font_description_new();
    pango_font_description_set_family(wanted, family);
    pango_font_description_set_absolute_size(wanted, 13 * PANGO_SCALE);

    PangoFont* font = pango_context_load_font(context_, wanted);
    if (font) {
        PangoFontDescription* actual = pango_font_describe(font);
        const char* found = pango_font_description_get_family(actual);
        if (!found || strcasecmp(found, family) != 0) {
            std::fprintf(stderr, "warning: font \"%s\" not found, using \"%s\"\n", family,
                         found ? found : "unknown");
        }
        pango_font_description_free(actual);
        g_object_unref(font);
    } else {
        std::fprintf(stderr, "warning: no font found for \"%s\"\n", family);
    }
    pango_font_description_free(wanted);
}

int TextRasterizer::lineCount(const std::string& text, const TextStyle& style, int maxWidth) const {
    if (text.empty()) return 0;
    PangoLayout* layout = pango_layout_new(context_);
    PangoFontDescription* font = describe(style, 1.0f);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    if (maxWidth > 0) {
        pango_layout_set_width(layout, maxWidth * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    }
    const int lines = pango_layout_get_line_count(layout);
    pango_font_description_free(font);
    g_object_unref(layout);
    return lines;
}

TextBitmap TextRasterizer::rasterize(const std::string& text, const TextStyle& style, float scale,
                                     int maxWidth) const {
    PangoLayout* layout = pango_layout_new(context_);
    PangoFontDescription* font = describe(style, scale);
    pango_layout_set_font_description(layout, font);
    // Line breaks are drawn as such only for text that starts at the top of its box (a preview).
    pango_layout_set_single_paragraph_mode(layout, style.top ? FALSE : TRUE);

    // Height of a capital letter, used to centre text the same way for any font.
    float capHeight = 0;
    if (!style.icon) {
        pango_layout_set_text(layout, "H", -1);
        PangoRectangle ink;
        pango_layout_get_pixel_extents(layout, &ink, nullptr);
        capHeight = static_cast<float>(ink.height);
    }

    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    if (style.litBytes > 0) {
        // Sung words get their own colour; the rest keeps the style's.
        PangoAttrList* attributes = pango_attr_list_new();
        const auto channel = [](float value) {
            return static_cast<guint16>(std::clamp(value, 0.0f, 1.0f) * 65535.0f + 0.5f);
        };
        const guint end = static_cast<guint>(std::min(style.litBytes, text.size()));
        for (PangoAttribute* attribute :
             {pango_attr_foreground_new(channel(style.litColor.r), channel(style.litColor.g),
                                        channel(style.litColor.b)),
              pango_attr_foreground_alpha_new(channel(style.litColor.a))}) {
            attribute->start_index = 0;
            attribute->end_index = end;
            pango_attr_list_insert(attributes, attribute);
        }
        pango_layout_set_attributes(layout, attributes);
        pango_attr_list_unref(attributes);
    }
    if (maxWidth > 0) {
        pango_layout_set_width(layout, maxWidth * PANGO_SCALE);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        if (style.maxLines > 1 && style.top) {
            // A preview has several paragraphs, and Pango's line limit counts per paragraph, so
            // the text is cut after the last line that fits and an ellipsis is added by hand.
            pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
            pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            if (pango_layout_get_line_count(layout) > style.maxLines) {
                PangoLayoutLine* last = pango_layout_get_line_readonly(layout, style.maxLines - 1);
                std::size_t end = static_cast<std::size_t>(last->start_index + last->length);
                end = std::min(end, text.size());
                while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' ')) --end;
                while (end > 0 && end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
                const std::string cut = text.substr(0, end) + "\u2026";
                pango_layout_set_text(layout, cut.c_str(), static_cast<int>(cut.size()));
            }
        } else if (style.maxLines > 1) {
            pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            pango_layout_set_height(layout, -style.maxLines);  // negative counts lines
            if (style.centred) pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
        }
    }

    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    const float baseline = static_cast<float>(pango_layout_get_baseline(layout)) / PANGO_SCALE;

    // The bitmap covers both boxes (glyphs may stick out of the logical one),
    // plus a pixel of room for antialiasing.
    const int left = std::min(ink.x, logical.x) - 1;
    const int top = std::min(ink.y, logical.y) - 1;
    const int right = std::max(ink.x + ink.width, logical.x + logical.width) + 1;
    const int bottom = std::max(ink.y + ink.height, logical.y + logical.height) + 1;

    TextBitmap bitmap;
    bitmap.width = right - left;
    bitmap.height = bottom - top;
    bitmap.startX = static_cast<float>(logical.x - left);
    if (style.maxLines > 1) {
        // Wrapped text is centred as a block.
        bitmap.anchorX = logical.x + logical.width / 2.0f - left;
        bitmap.anchorY = logical.y + logical.height / 2.0f - top;
    } else if (style.icon) {
        bitmap.anchorX = ink.x + ink.width / 2.0f - left;
        bitmap.anchorY = ink.y + ink.height / 2.0f - top;
    } else {
        bitmap.anchorX = logical.x + logical.width / 2.0f - left;
        bitmap.anchorY = baseline - capHeight / 2.0f - top;
    }
    bitmap.pixels.assign(static_cast<std::size_t>(bitmap.width) * bitmap.height * 4, 0);

    cairo_surface_t* surface = cairo_image_surface_create_for_data(
        bitmap.pixels.data(), CAIRO_FORMAT_ARGB32, bitmap.width, bitmap.height, bitmap.width * 4);
    cairo_t* cairo = cairo_create(surface);
    const bool ok = cairo_status(cairo) == CAIRO_STATUS_SUCCESS;
    if (ok) {
        cairo_set_source_rgba(cairo, style.color.r, style.color.g, style.color.b, style.color.a);
        cairo_move_to(cairo, -left, -top);
        pango_cairo_show_layout(cairo, layout);
        // Qt draws bold text heavier than the font's own Bold, so bar-new's bold text
        // has more ink than a plain Pango render. The same extra is added here, as an
        // outline of the glyphs, in proportion to the size.
        if (!style.icon && style.weight >= 600 && theme::boldExtra > 0) {
            cairo_move_to(cairo, -left, -top);
            pango_cairo_layout_path(cairo, layout);
            cairo_set_line_width(cairo, theme::boldExtra * style.size * scale);
            cairo_set_line_join(cairo, CAIRO_LINE_JOIN_ROUND);
            cairo_stroke(cairo);
        }
        cairo_surface_flush(surface);
    }
    cairo_destroy(cairo);
    cairo_surface_destroy(surface);
    pango_font_description_free(font);
    g_object_unref(layout);
    if (!ok) throw std::runtime_error("could not rasterize text");
    return bitmap;
}
