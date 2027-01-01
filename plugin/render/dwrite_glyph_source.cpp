#include "dwrite_glyph_source.hpp"

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace text3d::win {

namespace {

// IDWriteGeometrySink (= ID2D1SimplifiedGeometrySink) → OutlineBuilder (折れ線) か CurveRecorder (曲線のまま)。スタック上でだけ使う
template <class Builder>
class OutlineSink final : public IDWriteGeometrySink {
public:
    explicit OutlineSink(Builder& builder) : builder_(builder) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID2D1SimplifiedGeometrySink)) {
            *object = static_cast<IDWriteGeometrySink*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE mode) override {
        builder_.set_fill_rule(mode == D2D1_FILL_MODE_ALTERNATE ? FillRule::EvenOdd : FillRule::NonZero);
    }
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT) override {}
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN) override { builder_.move_to({p.x, p.y}); }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* points, UINT32 count) override {
        for (UINT32 i = 0; i < count; ++i) builder_.line_to({points[i].x, points[i].y});
    }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* beziers, UINT32 count) override {
        for (UINT32 i = 0; i < count; ++i) {
            const auto& b = beziers[i];
            builder_.cubic_to({b.point1.x, b.point1.y}, {b.point2.x, b.point2.y}, {b.point3.x, b.point3.y});
        }
    }
    // 塗りつぶしでは開いた図形も閉じて扱うので、D2D1_FIGURE_END の種類に関係なく閉じる
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END) override { builder_.close(); }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

private:
    Builder& builder_;
};

// フォントフォールバックに文字列を渡すための最小の IDWriteTextAnalysisSource。スタック上でだけ使う
class SingleTextSource final : public IDWriteTextAnalysisSource {
public:
    SingleTextSource(const wchar_t* text, UINT32 length, const wchar_t* locale)
        : text_(text), length_(length), locale_(locale) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
            *object = static_cast<IDWriteTextAnalysisSource*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 position, const WCHAR** text, UINT32* text_len) override {
        if (position >= length_) {
            *text = nullptr;
            *text_len = 0;
        } else {
            *text = text_ + position;
            *text_len = length_ - position;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 position, const WCHAR** text, UINT32* text_len) override {
        if (position == 0 || position > length_) {
            *text = nullptr;
            *text_len = 0;
        } else {
            *text = text_;
            *text_len = position;
        }
        return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 position, UINT32* text_len, const WCHAR** locale) override {
        *text_len = position < length_ ? length_ - position : 0;
        *locale = locale_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32 position, UINT32* text_len,
                                                     IDWriteNumberSubstitution** substitution) override {
        *text_len = position < length_ ? length_ - position : 0;
        *substitution = nullptr;
        return S_OK;
    }

private:
    const wchar_t* text_;
    UINT32 length_;
    const wchar_t* locale_;
};

// 漢字の字形の地域差 (Han unification) は日本語を優先する
constexpr wchar_t kFallbackLocale[] = L"ja-JP";

UINT32 to_utf16(char32_t c, wchar_t (&buf)[2]) {
    if (c >= 0x10000 && c <= 0x10FFFF) {
        const char32_t v = c - 0x10000;
        buf[0] = static_cast<wchar_t>(0xD800 + (v >> 10));
        buf[1] = static_cast<wchar_t>(0xDC00 + (v & 0x3FF));
        return 2;
    }
    buf[0] = static_cast<wchar_t>(c <= 0xFFFF ? c : 0xFFFD);
    return 1;
}

UINT16 glyph_index(IDWriteFontFace* face, char32_t c) {
    const UINT32 cp = static_cast<UINT32>(c);
    UINT16 index = 0;
    if (FAILED(face->GetGlyphIndices(&cp, 1, &index))) return 0;
    return index;
}

std::wstring family_name_of(IDWriteFont* font) {
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteLocalizedStrings> names;
    if (FAILED(font->GetFontFamily(&family)) || FAILED(family->GetFamilyNames(&names))) return {};
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) index = 0;
    UINT32 length = 0;
    if (FAILED(names->GetStringLength(index, &length))) return {};
    std::wstring name(length + 1, L'\0');
    if (FAILED(names->GetString(index, name.data(), length + 1))) return {};
    name.resize(length);
    return name;
}

}  // namespace

ComPtr<IDWriteFactory2> create_dwrite_factory() {
    ComPtr<IDWriteFactory2> factory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                                   reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) {
        return nullptr;
    }
    return factory;
}

ComPtr<IDWriteFont> find_system_font(IDWriteFactory* factory, const wchar_t* family_name, bool* exact) {
    if (exact) *exact = false;
    if (!factory) return nullptr;
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(factory->GetSystemFontCollection(&collection, FALSE))) return nullptr;
    for (const wchar_t* name : {family_name, L"Yu Gothic UI", L"Segoe UI"}) {
        if (!name || !*name) continue;
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (FAILED(collection->FindFamilyName(name, &index, &exists)) || !exists) continue;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteFont> font;
        if (FAILED(collection->GetFontFamily(index, &family))) continue;
        if (FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                DWRITE_FONT_STYLE_NORMAL, &font))) {
            continue;
        }
        if (exact) *exact = name == family_name;
        return font;
    }
    return nullptr;
}

DWriteGlyphSource::DWriteGlyphSource(IDWriteFactory2* factory, IDWriteFont* font, float size, float tolerance)
    : factory_(factory), size_(std::max(size, 0.0f)), tolerance_(tolerance) {
    if (!font) return;
    if (FAILED(font->CreateFontFace(&face_))) {
        face_ = nullptr;
        return;
    }
    face_->GetMetrics(&font_metrics_);
    if (font_metrics_.designUnitsPerEm == 0) {
        face_ = nullptr;
        return;
    }
    family_name_ = family_name_of(font);
    weight_ = font->GetWeight();
    style_ = font->GetStyle();
    stretch_ = font->GetStretch();
    if (factory_) {
        if (FAILED(factory_->GetSystemFontFallback(&fallback_))) fallback_ = nullptr;
    }
}

FontMetrics DWriteGlyphSource::metrics() {
    if (!face_) return {};
    const float k = size_ / static_cast<float>(font_metrics_.designUnitsPerEm);
    return {static_cast<float>(font_metrics_.ascent) * k, static_cast<float>(font_metrics_.descent) * k,
            static_cast<float>(font_metrics_.lineGap) * k};
}

GlyphData DWriteGlyphSource::load(IDWriteFontFace* face, UINT16 index, float em_size) const {
    GlyphData data;
    DWRITE_FONT_METRICS fm{};
    face->GetMetrics(&fm);
    DWRITE_GLYPH_METRICS gm{};
    if (fm.designUnitsPerEm > 0 && SUCCEEDED(face->GetDesignGlyphMetrics(&index, 1, &gm, FALSE))) {
        data.advance = static_cast<float>(gm.advanceWidth) * em_size / static_cast<float>(fm.designUnitsPerEm);
    }
    if (em_size > 0.0f) {
        OutlineBuilder builder(tolerance_);
        OutlineSink sink(builder);
        if (SUCCEEDED(face->GetGlyphRunOutline(em_size, &index, nullptr, nullptr, 1, FALSE, FALSE, &sink))) {
            data.outline = builder.finish();
        }
    }
    return data;
}

bool DWriteGlyphSource::find_fallback(char32_t code_point, ComPtr<IDWriteFontFace>& face, UINT16& index,
                                      float& scale) const {
    if (!fallback_) return false;
    wchar_t buf[2];
    const UINT32 len = to_utf16(code_point, buf);
    SingleTextSource source(buf, len, kFallbackLocale);
    UINT32 mapped_length = 0;
    ComPtr<IDWriteFont> mapped;
    scale = 1.0f;
    if (FAILED(fallback_->MapCharacters(&source, 0, len, nullptr, family_name_.empty() ? nullptr : family_name_.c_str(),
                                        weight_, style_, stretch_, &mapped_length, &mapped, &scale)) ||
        !mapped) {
        return false;
    }
    if (FAILED(mapped->CreateFontFace(&face))) return false;
    index = glyph_index(face.Get(), code_point);
    if (!(scale > 0.0f) || !std::isfinite(scale)) scale = 1.0f;
    return index != 0;
}

const GlyphData& DWriteGlyphSource::glyph(char32_t code_point) {
    if (!face_) return empty_;
    auto it = cache_.find(code_point);
    if (it != cache_.end()) return it->second;

    const Found found = find(code_point);
    fallback_count_ += found.fallback;
    missing_count_ += found.index == 0;
    return cache_.emplace(code_point, load(found.face.Get(), found.index, found.size)).first->second;
}

DWriteGlyphSource::Found DWriteGlyphSource::find(char32_t code_point) const {
    Found found{face_, glyph_index(face_.Get(), code_point), size_, false};
    if (found.index != 0) return found;
    ComPtr<IDWriteFontFace> face;
    UINT16 index = 0;
    float scale = 1.0f;
    if (find_fallback(code_point, face, index, scale)) return {face, index, size_ * scale, true};
    return found;  // どのフォントにも無い: 主フォントの .notdef (グリフ 0) を描く
}

std::vector<BezierContour> DWriteGlyphSource::curves(char32_t code_point) {
    if (!face_) return {};
    const Found found = find(code_point);
    CurveRecorder recorder;
    OutlineSink sink(recorder);
    if (!(found.size > 0.0f) || FAILED(found.face->GetGlyphRunOutline(found.size, &found.index, nullptr, nullptr, 1, FALSE, FALSE, &sink))) return {};
    return recorder.finish();
}

}  // namespace text3d::win
