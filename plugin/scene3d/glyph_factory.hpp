#pragma once
// 3Dシーン プラグイン: DirectWrite で字形を作る GlyphSourceFactory
//
// フォントは本体の get_font() (本体が読み込んだフォントも含む) で探し、無ければシステムのフォントから探す。
//   - メディアオブジェクト: 描画中の EDIT_SECTION を set_edit_section() で渡す (get_font を直接使う)
//   - エディタ: 形は裏のスレッドで作るので get_font を呼べない。画面のスレッドで remember_font() して
//     IDWriteFont を覚えておき、裏のスレッドではそれを使う (無ければシステムのフォント)
#include "aviutl2_sdk.hpp"

#include <dwrite_2.h>
#include <wrl/client.h>

#include <map>
#include <mutex>
#include <string>

#include "scene3d/shape.hpp"

namespace scene3d::plugin {

class DWriteGlyphFactory final : public GlyphSourceFactory {
public:
    explicit DWriteGlyphFactory(IDWriteFactory2* factory) : factory_(factory) {}

    void set_edit_section(EDIT_SECTION* edit) { edit_ = edit; }
    // name (UTF-8) のフォントを本体で探して覚えておく。見つからなければ何もしない
    void remember_font(const std::string& name, IDWriteFont* font);
    bool knows_font(const std::string& name);
    std::size_t font_count();  // 覚えた数 (増えたら、文字の形が変わったかもしれない)

    std::unique_ptr<text3d::GlyphSource> open(std::string_view font, float size, float curve_tolerance) override;

    std::unique_ptr<text3d::GlyphSource> open_styled(std::string_view font, float size, float curve_tolerance, bool bold,

                                                         bool italic) override;

private:
    Microsoft::WRL::ComPtr<IDWriteFactory2> factory_;
    EDIT_SECTION* edit_ = nullptr;
    std::mutex mutex_;
    std::map<std::string, Microsoft::WRL::ComPtr<IDWriteFont>> fonts_;
};

}  // namespace scene3d::plugin
