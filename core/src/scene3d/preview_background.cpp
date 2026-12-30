#include "scene3d/preview_background.hpp"

#include <algorithm>
#include <iterator>

namespace scene3d {

namespace {

// これより明るい所では暗い線を使う (明るい線は半透明の白なので、中くらいの灰色では暗い線の方がよく見える)
constexpr float kDarkLineFrom = 0.45f;

float brightness_at(const BackdropTone& tone, float at) { return tone.top + (tone.bottom - tone.top) * std::clamp(at, 0.0f, 1.0f); }

}  // namespace

void remember_color(std::vector<std::uint32_t>& recent, std::uint32_t color) {
    color &= 0xFFFFFFu;
    if (!recent.empty() && recent.front() == color) return;
    std::erase(recent, color);
    recent.insert(recent.begin(), color);
    if (recent.size() > kRecentColors) recent.resize(kRecentColors);
}

PreviewBackgroundKind next_background(const PreviewBackground& now) {
    using enum PreviewBackgroundKind;
    static constexpr PreviewBackgroundKind kOrder[] = {Gray, Checker, Black, White, Color, Gradient, Image};
    static_assert(std::size(kOrder) == kPreviewBackgroundKinds);
    const auto at = std::find(std::begin(kOrder), std::end(kOrder), now.kind);
    const PreviewBackgroundKind next = at == std::end(kOrder) || at + 1 == std::end(kOrder) ? Gray : at[1];
    return next == Image && now.image.empty() ? Gray : next;
}

float shown_brightness(std::uint32_t color) {
    const auto part = [color](int shift) { return static_cast<float>((color >> shift) & 0xFFu) / 255.0f; };
    return part(16) * 0.2126f + part(8) * 0.7152f + part(0) * 0.0722f;
}

bool dark_line_at(const BackdropTone& tone, float at) { return brightness_at(tone, at) > kDarkLineFrom; }

std::optional<float> tone_switch(const BackdropTone& tone) {
    if (dark_line_at(tone, 0.0f) == dark_line_at(tone, 1.0f)) return std::nullopt;
    return std::clamp((kDarkLineFrom - tone.top) / (tone.bottom - tone.top), 0.0f, 1.0f);
}

BackdropTone cover_tone(const BackdropTone& tone, float over, float opacity) {
    const float k = std::clamp(opacity, 0.0f, 1.0f);
    return {tone.top + (over - tone.top) * k, tone.bottom + (over - tone.bottom) * k};
}

ImagePlacement place_image(float frame_width, float frame_height, float image_width, float image_height, ImageFit fit) {
    ImagePlacement p;
    p.width = frame_width;
    p.height = frame_height;
    if (!(image_width > 0.0f) || !(image_height > 0.0f) || !(frame_width > 0.0f) || !(frame_height > 0.0f)) return p;
    const float sx = frame_width / image_width, sy = frame_height / image_height;
    if (fit == ImageFit::Contain) {
        const float s = std::min(sx, sy);
        p.width = image_width * s;
        p.height = image_height * s;
        p.x = (frame_width - p.width) * 0.5f;
        p.y = (frame_height - p.height) * 0.5f;
    } else if (fit == ImageFit::Cover) {
        const float s = std::max(sx, sy);
        const float u = frame_width / (image_width * s), v = frame_height / (image_height * s);
        p.u0 = (1.0f - u) * 0.5f;
        p.u1 = p.u0 + u;
        p.v0 = (1.0f - v) * 0.5f;
        p.v1 = p.v0 + v;
    }
    return p;
}

}  // namespace scene3d
