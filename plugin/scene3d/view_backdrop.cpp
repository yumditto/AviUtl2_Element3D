#include "view_backdrop.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <utility>
#include <variant>
#include <vector>

#include "common.hpp"
#include "image_file.hpp"
#include "text3d/pbr.hpp"
#include "ui_theme.hpp"

namespace scene3d::plugin {

namespace {

constexpr int kImageMax = 4096;  // 視点に敷く絵の、縦横の上限 (大きな写真は縮めて持つ)

std::uint8_t to_byte(float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

// HDR の画像は、明るすぎる所を切って画面の色にする
text3d::Rgba8Image shown_image(const text3d::EnvImage& hdr) {
    text3d::Rgba8Image out;
    out.width = hdr.width;
    out.height = hdr.height;
    out.pixels.resize(hdr.texels.size() * 4);
    for (std::size_t i = 0; i < hdr.texels.size(); ++i) {
        const text3d::Vec3 c = hdr.texels[i];
        const float v[3] = {c.x, c.y, c.z};
        for (std::size_t k = 0; k < 3; ++k) out.pixels[i * 4 + k] = to_byte(text3d::linear_to_srgb(std::clamp(v[k], 0.0f, 1.0f)));
        out.pixels[i * 4 + 3] = 255;
    }
    return out;
}

// 上の 1/3 と下の 1/3 の平均の明るさ。透ける所は、下の灰色 (view_bg) と混ぜる
BackdropTone image_tone(const text3d::Rgba8Image& image, float behind) {
    const auto mean = [&](int y0, int y1) {
        double sum = 0.0;
        std::size_t n = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < image.width; ++x, ++n) {
                const std::uint8_t* p = &image.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4];
                const float c = shown_brightness((static_cast<std::uint32_t>(p[0]) << 16) | (static_cast<std::uint32_t>(p[1]) << 8) | p[2]);
                sum += behind + (c - behind) * (static_cast<float>(p[3]) / 255.0f);
            }
        }
        return n > 0 ? static_cast<float>(sum / static_cast<double>(n)) : behind;
    };
    const int third = std::max(image.height / 3, 1);
    return {mean(0, third), mean(image.height - third, image.height)};
}

constexpr std::uint32_t rgb_of(ImU32 c) {
    return ((c >> IM_COL32_R_SHIFT) & 0xFFu) << 16 | ((c >> IM_COL32_G_SHIFT) & 0xFFu) << 8 | ((c >> IM_COL32_B_SHIFT) & 0xFFu);
}
constexpr std::uint32_t kGray = rgb_of(ui::color::view_bg);

}  // namespace

//---------------------------------------------------------------------
//	「画像」の絵
//---------------------------------------------------------------------
BackdropImage::Loaded BackdropImage::load(std::string path) {
    Loaded out;
    try {
        std::wstring error;
        text3d::win::ImageData data;
        text3d::win::ImageReadOptions options;
        options.shrink_width = kImageMax / 2;
        if (!text3d::win::read_image_file(from_utf8(path), options, data, error)) {
            out.error = to_utf8(error.empty() ? std::wstring(L"画像を読めません") : error);
            return out;
        }
        if (auto* rgba = std::get_if<text3d::Rgba8Image>(&data)) {
            out.image = std::move(*rgba);
        } else if (const auto* hdr = std::get_if<text3d::EnvImage>(&data)) {
            out.image = shown_image(*hdr);
        }
        if (out.image.empty()) {
            out.error = "画像が空です";
            return out;
        }
        out.width = static_cast<float>(out.image.width);
        out.height = static_cast<float>(out.image.height);
        out.tone = image_tone(out.image, shown_brightness(kGray));
    } catch (const std::exception&) {
        out = Loaded{};
        out.error = "メモリが足りません";
    }
    return out;
}

void BackdropImage::start() {
    started_ = wanted_;
    try {
        loading_ = std::async(std::launch::async, &BackdropImage::load, started_);
    } catch (const std::exception&) {  // スレッドを作れない
        error_ = "画像を読めません";
    }
}

void BackdropImage::want(const std::string& path) {
    if (path == wanted_) return;
    wanted_ = path;
    error_.clear();
    if (path.empty()) {
        levels_.clear();
        started_.clear();
    } else if (!loading_.valid()) {  // 読んでいる途中なら、終わってから次を始める (upload)
        start();
    }
}

bool BackdropImage::upload(ID3D11Device* device) {
    if (!loading_.valid() || loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    Loaded done = loading_.get();
    if (started_ != wanted_) {  // 読んでいる間に、別の画像を選んだ
        if (!wanted_.empty()) start();
        return true;
    }
    levels_.clear();
    error_ = std::move(done.error);
    if (!device || done.image.empty()) return true;
    const std::vector<text3d::Rgba8Image> mips = text3d::build_mips(std::move(done.image), true);
    std::size_t first = 0;
    while (first + 1 < mips.size() && std::max(mips[first].width, mips[first].height) > kImageMax) ++first;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(mips[first].width);
    td.Height = static_cast<UINT>(mips[first].height);
    td.MipLevels = static_cast<UINT>(mips.size() - first);
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    for (std::size_t i = first; i < mips.size(); ++i) data.push_back({mips[i].pixels.data(), static_cast<UINT>(mips[i].width) * 4, 0});
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    bool ok = SUCCEEDED(device->CreateTexture2D(&td, data.data(), &tex));
    for (UINT level = 0; ok && level < td.MipLevels; ++level) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.Format = td.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MostDetailedMip = level;
        vd.Texture2D.MipLevels = 1;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        ok = SUCCEEDED(device->CreateShaderResourceView(tex.Get(), &vd, &srv));
        if (ok) levels_.push_back(std::move(srv));
    }
    if (!ok) {
        levels_.clear();
        error_ = "画像を GPU に送れません";
        return true;
    }
    level_width_ = static_cast<float>(td.Width);
    width_ = done.width;
    height_ = done.height;
    tone_ = done.tone;
    return true;
}

void BackdropImage::reset() {
    if (loading_.valid()) loading_.wait();
    loading_ = {};
    levels_.clear();
    wanted_.clear();
    started_.clear();
    error_.clear();
}

ImTextureID BackdropImage::texture(float shown) const {
    if (levels_.empty()) return ImTextureID{};
    std::size_t i = 0;
    for (float w = level_width_ * 0.5f; i + 1 < levels_.size() && w >= shown; w *= 0.5f) ++i;  // 出す大きさより小さい絵は使わない
    return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(levels_[i].Get()));
}

//---------------------------------------------------------------------
//	敷く
//---------------------------------------------------------------------
namespace view_backdrop {

namespace {

// 市松模様。マスの大きさの四角を並べる代わりに、明るい方だけを横につないで描く
void checker(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float cell) {
    dl->AddRectFilled(mn, mx, ui::color::checker_dark);
    const float s = std::max(std::floor(cell), 1.0f);
    int row = 0;
    for (float y = mn.y; y < mx.y; y += s, ++row) {
        for (float x = mn.x + (row % 2 == 0 ? 0.0f : s); x < mx.x; x += s * 2.0f) {
            dl->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + s, mx.x), std::min(y + s, mx.y)), ui::color::checker_light);
        }
    }
}

void gradient(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float top_y, float bottom_y, ImU32 top, ImU32 bottom) {
    const float a = std::clamp(top_y, mn.y, mx.y), b = std::clamp(bottom_y, a, mx.y);
    if (a > mn.y) dl->AddRectFilled(mn, ImVec2(mx.x, a), top);
    dl->AddRectFilledMultiColor(ImVec2(mn.x, a), ImVec2(mx.x, b), top, top, bottom, bottom);
    if (b < mx.y) dl->AddRectFilled(ImVec2(mn.x, b), mx, bottom);
}

}  // namespace

void draw(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImVec2 frame_mn, ImVec2 frame_mx, const PreviewBackground& background,
          const BackdropImage* image, float cell) {
    switch (background.kind) {
        case PreviewBackgroundKind::Checker: checker(dl, mn, mx, cell); return;
        case PreviewBackgroundKind::Black: dl->AddRectFilled(mn, mx, IM_COL32_BLACK); return;
        case PreviewBackgroundKind::White: dl->AddRectFilled(mn, mx, IM_COL32_WHITE); return;
        case PreviewBackgroundKind::Color: dl->AddRectFilled(mn, mx, ui::hex(background.color)); return;
        case PreviewBackgroundKind::Gradient:
            gradient(dl, mn, mx, frame_mn.y, frame_mx.y, ui::hex(background.gradient_top), ui::hex(background.gradient_bottom));
            return;
        case PreviewBackgroundKind::Gray:
        case PreviewBackgroundKind::Image: break;
    }
    dl->AddRectFilled(mn, mx, ui::color::view_bg);
    if (background.kind != PreviewBackgroundKind::Image || !image || !image->ready()) return;
    const ImagePlacement p = place_image(frame_mx.x - frame_mn.x, frame_mx.y - frame_mn.y, image->width(), image->height(), background.fit);
    const ImVec2 at(frame_mn.x + p.x, frame_mn.y + p.y);
    const float shown = p.width / std::max(p.u1 - p.u0, 1e-4f);  // 切る前の幅
    dl->AddImage(ImTextureRef(image->texture(shown)), at, ImVec2(at.x + p.width, at.y + p.height), ImVec2(p.u0, p.v0), ImVec2(p.u1, p.v1));
}

BackdropTone tone_of(const PreviewBackground& background, const BackdropImage* image) {
    const auto flat = [](std::uint32_t rgb) { return BackdropTone{shown_brightness(rgb), shown_brightness(rgb)}; };
    switch (background.kind) {
        case PreviewBackgroundKind::Checker: {
            const float v = (shown_brightness(rgb_of(ui::color::checker_dark)) + shown_brightness(rgb_of(ui::color::checker_light))) * 0.5f;
            return {v, v};
        }
        case PreviewBackgroundKind::Black: return flat(0x000000);
        case PreviewBackgroundKind::White: return flat(0xFFFFFF);
        case PreviewBackgroundKind::Color: return flat(background.color);
        case PreviewBackgroundKind::Gradient: return {shown_brightness(background.gradient_top), shown_brightness(background.gradient_bottom)};
        case PreviewBackgroundKind::Image:
            if (image && image->ready()) return image->tone();
            break;
        case PreviewBackgroundKind::Gray: break;
    }
    return flat(kGray);
}

void by_tone(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float top, float bottom, const BackdropTone& tone,
             const std::function<void(bool dark)>& draw) {
    const std::optional<float> at = tone_switch(tone);
    if (!at) {
        draw(dark_line_at(tone, 0.5f));
        return;
    }
    const float y = std::floor(top + (bottom - top) * *at);
    dl->PushClipRect(mn, ImVec2(mx.x, y), true);
    draw(dark_line_at(tone, 0.0f));
    dl->PopClipRect();
    dl->PushClipRect(ImVec2(mn.x, y), mx, true);
    draw(dark_line_at(tone, 1.0f));
    dl->PopClipRect();
}

}  // namespace view_backdrop

}  // namespace scene3d::plugin
