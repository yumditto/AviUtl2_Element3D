#pragma once
// テスト用の字形 (曲線のあるもの)。文字の分解 (M2-83)・文字分解 (M2-84) のテストで使う
#include <map>
#include <memory>
#include <string_view>
#include <vector>

#include "scene3d/shape.hpp"
#include "text3d/outline.hpp"

namespace scene3d_test {

// 曲線のある字形: O = 丸い輪 (穴あり)、Q = 円 (端が曲線)、X = 重なった 2 本の画、i = 離れた 2 つ、ほかは文字ごとに幅の違う、角の丸い四角
class CurveFactory : public scene3d::GlyphSourceFactory {
public:
    class Source : public text3d::GlyphSource {
    public:
        Source(float size, float tolerance, bool bold) : size_(size), tolerance_(tolerance), bold_(bold) {}
        text3d::FontMetrics metrics() override { return {size_ * 0.8f, size_ * 0.2f, size_ * 0.1f}; }
        const text3d::GlyphData& glyph(char32_t c) override {
            auto it = cache_.find(c);
            if (it != cache_.end()) return it->second;
            text3d::GlyphData d;
            text3d::OutlineBuilder b(tolerance_);
            draw(c, b);
            d.outline = b.finish();
            d.advance = c == U' ' ? size_ * 0.3f : width(c) + size_ * 0.1f;
            return cache_.emplace(c, d).first->second;
        }
        std::vector<text3d::BezierContour> curves(char32_t c) override {
            text3d::CurveRecorder r;
            draw(c, r);
            return r.finish();
        }

    private:
        float width(char32_t c) const { return size_ * (0.4f + 0.04f * static_cast<float>(c % 9) + (bold_ ? 0.1f : 0.0f)); }
        template <class B>
        void round_box(B& b, float x0, float y0, float x1, float y1, float r, bool reverse = false) const {
            const float k = 0.5523f * r;
            b.move_to({x0 + r, y0});
            if (!reverse) {
                b.line_to({x1 - r, y0});
                b.cubic_to({x1 - r + k, y0}, {x1, y0 + r - k}, {x1, y0 + r});
                b.line_to({x1, y1 - r});
                b.cubic_to({x1, y1 - r + k}, {x1 - r + k, y1}, {x1 - r, y1});
                b.line_to({x0 + r, y1});
                b.cubic_to({x0 + r - k, y1}, {x0, y1 - r + k}, {x0, y1 - r});
                b.line_to({x0, y0 + r});
                b.cubic_to({x0, y0 + r - k}, {x0 + r - k, y0}, {x0 + r, y0});
            } else {
                b.cubic_to({x0 + r - k, y0}, {x0, y0 + r - k}, {x0, y0 + r});
                b.line_to({x0, y1 - r});
                b.cubic_to({x0, y1 - r + k}, {x0 + r - k, y1}, {x0 + r, y1});
                b.line_to({x1 - r, y1});
                b.cubic_to({x1 - r + k, y1}, {x1, y1 - r + k}, {x1, y1 - r});
                b.line_to({x1, y0 + r});
                b.cubic_to({x1, y0 + r - k}, {x1 - r + k, y0}, {x1 - r, y0});
            }
            b.close();
        }
        template <class B>
        void draw(char32_t c, B& b) const {
            if (c == U' ') return;
            const float w = width(c), s = size_, top = -s * (0.5f + 0.03f * static_cast<float>(c % 7));
            if (c == U'O') {
                round_box(b, 0.0f, top, w, 0.0f, s * 0.25f);
                round_box(b, w * 0.25f, top * 0.75f, w * 0.75f, top * 0.25f, s * 0.1f, true);
            } else if (c == U'Q') {
                round_box(b, 0.0f, -w, w, 0.0f, w * 0.5f);
            } else if (c == U'X') {
                round_box(b, 0.0f, top * 0.6f, w, top * 0.35f, s * 0.05f);  // 横の画
                round_box(b, w * 0.4f, top, w * 0.65f, 0.0f, s * 0.05f);    // 縦の画 (重なる)
            } else if (c == U'i') {
                round_box(b, 0.0f, top * 0.7f, w * 0.4f, 0.0f, s * 0.04f);
                round_box(b, 0.0f, top, w * 0.4f, top * 0.8f, s * 0.04f);
            } else {
                round_box(b, 0.0f, top, w, 0.0f, s * 0.1f);
            }
        }
        float size_, tolerance_;
        bool bold_;
        std::map<char32_t, text3d::GlyphData> cache_;
    };
    std::unique_ptr<text3d::GlyphSource> open(std::string_view font, float size, float tolerance) override {
        return open_styled(font, size, tolerance, false, false);
    }
    std::unique_ptr<text3d::GlyphSource> open_styled(std::string_view, float size, float tolerance, bool bold, bool) override {
        return std::make_unique<Source>(size, tolerance, bold);
    }
};

}  // namespace scene3d_test
