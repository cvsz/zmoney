#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <hb-ft.h>
#include <hb.h>

#include <unicode/brkiter.h>
#include <unicode/locid.h>
#include <unicode/unistr.h>

struct RgbColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

class SubtitleOverlayRenderer {
public:
    SubtitleOverlayRenderer(const std::string& font_path, unsigned int pixel_size = 54)
        : pixel_size_(pixel_size) {
        if (FT_Init_FreeType(&ft_lib_) != 0) {
            throw std::runtime_error("FT_Init_FreeType failed");
        }
        if (FT_New_Face(ft_lib_, font_path.c_str(), 0, &ft_face_) != 0) {
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("Failed to load font: " + font_path);
        }
        if (FT_Set_Pixel_Sizes(ft_face_, 0, pixel_size_) != 0) {
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("FT_Set_Pixel_Sizes failed");
        }

        hb_font_ = hb_ft_font_create_referenced(ft_face_);
        if (!hb_font_) {
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error("hb_ft_font_create_referenced failed");
        }
        hb_ft_font_set_funcs(hb_font_);

        UErrorCode status = U_ZERO_ERROR;
        line_breaker_.reset(
            icu::BreakIterator::createLineInstance(icu::Locale("th", "TH"), status));
        if (U_FAILURE(status) || !line_breaker_) {
            hb_font_destroy(hb_font_);
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error(
                std::string("ICU BreakIterator::createLineInstance failed: ") + u_errorName(status));
        }

        status = U_ZERO_ERROR;
        char_breaker_.reset(
            icu::BreakIterator::createCharacterInstance(icu::Locale("th", "TH"), status));
        if (U_FAILURE(status) || !char_breaker_) {
            line_breaker_.reset();
            hb_font_destroy(hb_font_);
            FT_Done_Face(ft_face_);
            FT_Done_FreeType(ft_lib_);
            throw std::runtime_error(
                std::string("ICU BreakIterator::createCharacterInstance failed: ") + u_errorName(status));
        }
    }

    ~SubtitleOverlayRenderer() {
        char_breaker_.reset();
        line_breaker_.reset();
        if (hb_font_) hb_font_destroy(hb_font_);
        if (ft_face_) FT_Done_Face(ft_face_);
        if (ft_lib_) FT_Done_FreeType(ft_lib_);
    }

    SubtitleOverlayRenderer(const SubtitleOverlayRenderer&) = delete;
    SubtitleOverlayRenderer& operator=(const SubtitleOverlayRenderer&) = delete;

    void draw_centered_caption(uint8_t* rgb_data,
                               int width,
                               int height,
                               int stride,
                               const std::string& utf8_text,
                               int bottom_margin_px = 320,
                               RgbColor text_color = {255, 255, 255},
                               RgbColor outline_color = {0, 0, 0},
                               float box_opacity = 0.62f,
                               int side_margin_px = 64) {
        if (utf8_text.empty()) return;

        const int pad_x = 28;
        const int pad_y = 18;
        const int max_text_width_px = std::max(120, width - (side_margin_px * 2) - (pad_x * 2));

        std::vector<ShapedLine> shaped_lines;
        int max_line_width = 0;

        for (const auto& para : split_explicit_lines(utf8_text)) {
            std::vector<std::string> wrapped = wrap_paragraph_icu(para, max_text_width_px);
            for (const auto& wline : wrapped) {
                ShapedLine sl = shape_line(wline);
                max_line_width = std::max(max_line_width, sl.width_px);
                shaped_lines.push_back(std::move(sl));
            }
        }

        if (shaped_lines.empty()) return;

        const int ascender = static_cast<int>(ft_face_->size->metrics.ascender >> 6);
        const int descender = static_cast<int>(-ft_face_->size->metrics.descender >> 6);
        const int line_height = static_cast<int>(ft_face_->size->metrics.height >> 6);
        const int total_text_h =
            ascender + descender + static_cast<int>(shaped_lines.size() - 1) * line_height;

        const int box_w = std::min(width - (side_margin_px * 2), max_line_width + pad_x * 2);
        const int box_h = total_text_h + pad_y * 2;
        const int box_x = (width - box_w) / 2;
        const int box_y = std::max(20, height - bottom_margin_px - box_h);

        if (box_opacity > 0.0f) {
            blend_rect(rgb_data, width, height, stride,
                       box_x, box_y, box_w, box_h,
                       {12, 14, 20}, box_opacity);
        }

        int baseline_y = box_y + pad_y + ascender;
        for (const auto& sl : shaped_lines) {
            const int start_x = (width - sl.width_px) / 2;

            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    rasterize_shaped_line(rgb_data, width, height, stride,
                                          sl, start_x + dx, baseline_y + dy, outline_color);
                }
            }

            rasterize_shaped_line(rgb_data, width, height, stride,
                                  sl, start_x, baseline_y, text_color);

            baseline_y += line_height;
        }
    }

private:
    struct ShapedGlyph {
        uint32_t glyph_id;
        int x_offset;
        int y_offset;
        int x_advance;
        int y_advance;
    };

    struct ShapedLine {
        std::vector<ShapedGlyph> glyphs;
        int width_px = 0;
    };

    static std::vector<std::string> split_explicit_lines(const std::string& text) {
        std::vector<std::string> out;
        size_t start = 0;
        while (true) {
            size_t pos = text.find('\n', start);
            if (pos == std::string::npos) {
                out.push_back(text.substr(start));
                break;
            }
            out.push_back(text.substr(start, pos - start));
            start = pos + 1;
        }
        return out;
    }

    static std::string trim_trailing_spaces(const std::string& s) {
        size_t end = s.size();
        while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) {
            --end;
        }
        return s.substr(0, end);
    }

    static std::string trim_leading_spaces(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
            ++start;
        }
        return s.substr(start);
    }

    std::vector<std::string> wrap_paragraph_icu(const std::string& utf8_para, int max_width_px) {
        if (utf8_para.empty()) return {""};

        icu::UnicodeString ustr = icu::UnicodeString::fromUTF8(utf8_para);
        line_breaker_->setText(ustr);

        std::vector<std::string> tokens;
        int32_t start = line_breaker_->first();
        for (int32_t end = line_breaker_->next();
             end != icu::BreakIterator::DONE;
             start = end, end = line_breaker_->next()) {
            std::string tok;
            ustr.tempSubStringBetween(start, end).toUTF8String(tok);
            if (!tok.empty()) {
                tokens.push_back(std::move(tok));
            }
        }

        std::vector<std::string> lines;
        std::string current_line;

        for (const auto& tok : tokens) {
            std::string candidate = current_line.empty()
                                        ? trim_leading_spaces(tok)
                                        : (current_line + tok);

            if (candidate.empty()) continue;

            const std::string trimmed_cand = trim_trailing_spaces(candidate);
            const int cand_width = shape_line(trimmed_cand).width_px;

            if (cand_width <= max_width_px) {
                current_line = std::move(candidate);
            } else if (!current_line.empty()) {
                lines.push_back(trim_trailing_spaces(current_line));
                current_line = trim_leading_spaces(tok);

                if (!current_line.empty() &&
                    shape_line(trim_trailing_spaces(current_line)).width_px > max_width_px) {
                    auto split_tok = split_oversized_token_by_grapheme(current_line, max_width_px);
                    for (size_t i = 0; i + 1 < split_tok.size(); ++i) {
                        lines.push_back(std::move(split_tok[i]));
                    }
                    current_line = split_tok.empty() ? "" : std::move(split_tok.back());
                }
            } else {
                auto split_tok = split_oversized_token_by_grapheme(
                    trim_leading_spaces(tok), max_width_px);
                for (size_t i = 0; i + 1 < split_tok.size(); ++i) {
                    lines.push_back(std::move(split_tok[i]));
                }
                current_line = split_tok.empty() ? "" : std::move(split_tok.back());
            }
        }

        if (!current_line.empty()) {
            lines.push_back(trim_trailing_spaces(current_line));
        }

        return lines;
    }

    std::vector<std::string> split_oversized_token_by_grapheme(const std::string& utf8_tok,
                                                               int max_width_px) {
        icu::UnicodeString ustr = icu::UnicodeString::fromUTF8(utf8_tok);
        char_breaker_->setText(ustr);

        std::vector<std::string> chunks;
        std::string cur;

        int32_t start = char_breaker_->first();
        for (int32_t end = char_breaker_->next();
             end != icu::BreakIterator::DONE;
             start = end, end = char_breaker_->next()) {
            std::string cluster;
            ustr.tempSubStringBetween(start, end).toUTF8String(cluster);

            std::string cand = cur + cluster;
            if (!cur.empty() && shape_line(cand).width_px > max_width_px) {
                chunks.push_back(std::move(cur));
                cur = std::move(cluster);
            } else {
                cur = std::move(cand);
            }
        }

        if (!cur.empty()) {
            chunks.push_back(std::move(cur));
        }
        return chunks;
    }

    ShapedLine shape_line(const std::string& utf8_line) {
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, utf8_line.c_str(), -1, 0, -1);
        hb_buffer_guess_segment_properties(buf);
        hb_shape(hb_font_, buf, nullptr, 0);

        unsigned int glyph_count = 0;
        const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &glyph_count);
        const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &glyph_count);

        ShapedLine result;
        result.glyphs.reserve(glyph_count);

        int pen_x_26_6 = 0;
        for (unsigned int i = 0; i < glyph_count; ++i) {
            ShapedGlyph g{};
            g.glyph_id = info[i].codepoint;
            g.x_offset = pos[i].x_offset >> 6;
            g.y_offset = pos[i].y_offset >> 6;
            g.x_advance = pos[i].x_advance >> 6;
            g.y_advance = pos[i].y_advance >> 6;
            pen_x_26_6 += pos[i].x_advance;
            result.glyphs.push_back(g);
        }

        result.width_px = pen_x_26_6 >> 6;
        hb_buffer_destroy(buf);
        return result;
    }

    void rasterize_shaped_line(uint8_t* rgb_data,
                               int width,
                               int height,
                               int stride,
                               const ShapedLine& sl,
                               int pen_x,
                               int baseline_y,
                               RgbColor color) {
        for (const auto& g : sl.glyphs) {
            if (FT_Load_Glyph(ft_face_, g.glyph_id, FT_LOAD_RENDER) == 0) {
                const FT_GlyphSlot slot = ft_face_->glyph;
                const FT_Bitmap& bmp = slot->bitmap;

                const int dst_x0 = pen_x + g.x_offset + slot->bitmap_left;
                const int dst_y0 = baseline_y - g.y_offset - slot->bitmap_top;

                for (unsigned int row = 0; row < bmp.rows; ++row) {
                    const int py = dst_y0 + static_cast<int>(row);
                    if (py < 0 || py >= height) continue;

                    uint8_t* dst_row = rgb_data + py * stride;
                    const uint8_t* src_row = bmp.buffer + row * bmp.pitch;

                    for (unsigned int col = 0; col < bmp.width; ++col) {
                        const int px = dst_x0 + static_cast<int>(col);
                        if (px < 0 || px >= width) continue;

                        const uint8_t alpha = src_row[col];
                        if (alpha == 0) continue;

                        uint8_t* p = dst_row + px * 3;
                        const uint32_t a = alpha;
                        const uint32_t inv_a = 255 - a;
                        p[0] = static_cast<uint8_t>((color.r * a + p[0] * inv_a) / 255);
                        p[1] = static_cast<uint8_t>((color.g * a + p[1] * inv_a) / 255);
                        p[2] = static_cast<uint8_t>((color.b * a + p[2] * inv_a) / 255);
                    }
                }
            }
            pen_x += g.x_advance;
            baseline_y -= g.y_advance;
        }
    }

    static void blend_rect(uint8_t* rgb_data,
                           int width,
                           int height,
                           int stride,
                           int rx,
                           int ry,
                           int rw,
                           int rh,
                           RgbColor color,
                           float opacity) {
        const int x0 = std::max(0, rx);
        const int y0 = std::max(0, ry);
        const int x1 = std::min(width, rx + rw);
        const int y1 = std::min(height, ry + rh);
        const uint32_t a = static_cast<uint32_t>(std::clamp(opacity, 0.0f, 1.0f) * 255.0f);
        const uint32_t inv_a = 255 - a;

        for (int y = y0; y < y1; ++y) {
            uint8_t* row = rgb_data + y * stride;
            for (int x = x0; x < x1; ++x) {
                uint8_t* p = row + x * 3;
                p[0] = static_cast<uint8_t>((color.r * a + p[0] * inv_a) / 255);
                p[1] = static_cast<uint8_t>((color.g * a + p[1] * inv_a) / 255);
                p[2] = static_cast<uint8_t>((color.b * a + p[2] * inv_a) / 255);
            }
        }
    }

    unsigned int pixel_size_;
    FT_Library ft_lib_ = nullptr;
    FT_Face ft_face_ = nullptr;
    hb_font_t* hb_font_ = nullptr;
    std::unique_ptr<icu::BreakIterator> line_breaker_;
    std::unique_ptr<icu::BreakIterator> char_breaker_;
};
