#pragma once
// DirectWrite から字形を取り出す GlyphSource の実装 (Windows 専用)
//
// - 主フォントに無い文字は、システムのフォントフォールバック (IDWriteFontFallback、Windows 8.1 以降) で
//   代わりのフォントを探す。それでも無ければ主フォントの .notdef (多くのフォントで「豆腐」の箱) を使う
// - IDWriteFont* (AviUtl2 の get_font() の戻り値) はコンストラクタの中でだけ使い、保持しない。
//   get_font() の戻り値の寿命が SDK で明記されていないため (自前の参照を持つ IDWriteFontFace を作って使う)
#include "aviutl2_sdk.hpp"

#include <d2d1.h>
#include <dwrite_2.h>
#include <wrl/client.h>

#include <string>
#include <unordered_map>
#include <vector>

#include "text3d/text_mesh.hpp"

namespace text3d::win {

class DWriteGlyphSource final : public GlyphSource {
public:
    // factory: フォールバックに使う (nullptr ならフォールバックしない)
    // font: 主フォント。size: 文字の大きさ (px = em サイズ)。tolerance: 曲線の平坦化の許容誤差 (px)
    DWriteGlyphSource(IDWriteFactory2* factory, IDWriteFont* font, float size, float tolerance);

    bool valid() const { return face_ != nullptr; }

    FontMetrics metrics() override;
    const GlyphData& glyph(char32_t code_point) override;
    std::vector<BezierContour> curves(char32_t code_point) override;

    // 統計 (ログ用)
    int fallback_count() const { return fallback_count_; }  // 別のフォントで描いた文字の種類数
    int missing_count() const { return missing_count_; }    // どのフォントにも無かった文字の種類数

private:
    // code_point を描く字形: 主フォント → 代わりのフォント → 主フォントの .notdef (index 0)
    struct Found {
        Microsoft::WRL::ComPtr<IDWriteFontFace> face;
        UINT16 index = 0;
        float size = 0.0f;  // em サイズ (px)
        bool fallback = false;
    };
    Found find(char32_t code_point) const;
    GlyphData load(IDWriteFontFace* face, UINT16 index, float em_size) const;
    bool find_fallback(char32_t code_point, Microsoft::WRL::ComPtr<IDWriteFontFace>& face, UINT16& index,
                       float& scale) const;

    Microsoft::WRL::ComPtr<IDWriteFactory2> factory_;
    Microsoft::WRL::ComPtr<IDWriteFontFallback> fallback_;
    Microsoft::WRL::ComPtr<IDWriteFontFace> face_;
    DWRITE_FONT_METRICS font_metrics_{};
    std::wstring family_name_;
    DWRITE_FONT_WEIGHT weight_ = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style_ = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch_ = DWRITE_FONT_STRETCH_NORMAL;
    float size_ = 0.0f;
    float tolerance_ = 0.25f;
    std::unordered_map<char32_t, GlyphData> cache_;
    GlyphData empty_;
    int fallback_count_ = 0;
    int missing_count_ = 0;
};

// 共有の DirectWrite ファクトリ (IDWriteFactory2 が使えない古い環境では nullptr)
Microsoft::WRL::ComPtr<IDWriteFactory2> create_dwrite_factory();

// AviUtl2 の get_font() で見つからなかったときの代替: システムのフォントから名前で探し、
// 無ければ "Yu Gothic UI" → "Segoe UI" の順で探す。exact (null でもよい) に、名前どおりのものが見つかったかを入れる
Microsoft::WRL::ComPtr<IDWriteFont> find_system_font(IDWriteFactory* factory, const wchar_t* family_name, bool* exact = nullptr);

}  // namespace text3d::win
