#include "glyph_factory.hpp"

#include "common.hpp"
#include "dwrite_glyph_source.hpp"

namespace scene3d::plugin {

void DWriteGlyphFactory::remember_font(const std::string& name, IDWriteFont* font) {
    if (!font) return;
    const std::lock_guard lock(mutex_);
    fonts_[name] = font;  // ComPtr が参照を持つ
}

bool DWriteGlyphFactory::knows_font(const std::string& name) {
    const std::lock_guard lock(mutex_);
    return fonts_.count(name) != 0;
}

std::size_t DWriteGlyphFactory::font_count() {
    const std::lock_guard lock(mutex_);
    return fonts_.size();
}

std::unique_ptr<text3d::GlyphSource> DWriteGlyphFactory::open(std::string_view font, float size,
                                                               float curve_tolerance) {
    return open_styled(font, size, curve_tolerance, false, false);
}

std::unique_ptr<text3d::GlyphSource> DWriteGlyphFactory::open_styled(std::string_view font, float size,
                                                                     float curve_tolerance, bool bold, bool italic) {
    if (!factory_) return nullptr;
    const std::wstring name = from_utf8(font);
    Microsoft::WRL::ComPtr<IDWriteFont> found;
    if (edit_ && edit_->get_font && !name.empty()) found = edit_->get_font(name.c_str());
    if (!found) {
        const std::lock_guard lock(mutex_);
        const auto it = fonts_.find(std::string(font));
        if (it != fonts_.end()) found = it->second;
    }
    if (!found) found = text3d::win::find_system_font(factory_.Get(), name.c_str());
    if (!found) return nullptr;
    if (bold || italic) {
        // 同じファミリーの太字・斜体 (無ければ DirectWrite が近いもの・擬似の太字/斜体を選ぶ)
        Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
        Microsoft::WRL::ComPtr<IDWriteFont> styled;
        if (SUCCEEDED(found->GetFontFamily(&family)) &&
            SUCCEEDED(family->GetFirstMatchingFont(bold ? DWRITE_FONT_WEIGHT_BOLD : found->GetWeight(), found->GetStretch(),
                                                   italic ? DWRITE_FONT_STYLE_ITALIC : found->GetStyle(), &styled)) &&
            styled) {
            found = styled;
        }
    }
    auto source = std::make_unique<text3d::win::DWriteGlyphSource>(factory_.Get(), found.Get(), size, curve_tolerance);
    if (!source->valid()) return nullptr;
    return source;
}

}  // namespace scene3d::plugin
