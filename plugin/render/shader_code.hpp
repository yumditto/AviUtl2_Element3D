#pragma once
// シェーダの中間コード (M2-58。docs/m3-foundation.md)
//
// ふだんは、ビルド時に fxc で作ってプラグインのリソースに入れたものを渡すだけ (コンパイルしない)。
// 次のときは、今までどおり実行時に D3DCompile でコンパイルする:
//   - fxc の無い環境でビルドした (MinGW など)
//   - 環境変数 SCENE3D_RUNTIME_SHADERS を付けて AviUtl2 を開いた (開発用)
//       1            … 埋め込んである .hlsl をコンパイルする
//       フォルダ      … そのフォルダの .hlsl を読んでコンパイルする (HLSL だけ直して試せる)
// シェーダの一覧は shaders.cmake
#include <d3dcommon.h>
#include <wrl/client.h>

#include <span>
#include <string>

namespace text3d::win {

// シェーダの中間コードを用意する。file は .hlsl の名前 (拡張子なし)、defines は shaders.cmake の一覧と同じ並び。
// どのスレッドから呼んでもよい。作れなければ false (error に理由)
bool load_shader(const char* file, const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& out,
                 std::wstring& error, const D3D_SHADER_MACRO* defines = nullptr);

// どちらで動いているか (ログ・見た目のテスト用)
struct ShaderCodeStatus {
    bool built_in = false;  // ビルド時に作ったものを使う
    std::wstring note;      // どちらを使うかと、その理由
    int loaded = 0;         // ここまでに渡した、ビルド時に作ったものの数
    int compiled = 0;       // ここまでに実行時にコンパイルした数
    int unlisted = 0;       // そのうち、shaders.cmake の一覧に無かった数 (足し忘れ。見た目のテストで失敗にする)
};
ShaderCodeStatus shader_code_status();

// --- 見た目のテストの --shaders 用 (一覧の全部を確かめる) ---
struct ShaderVariant {
    const char* file;
    const char* entry;
    const char* target;
    const char* defines;  // 「名前=値」を空白でつないだもの
    int id;               // リソースの番号
};
std::span<const ShaderVariant> shader_variants();
// ビルド時に作ったもの。入っていなければ null
Microsoft::WRL::ComPtr<ID3DBlob> built_shader(const ShaderVariant& variant);
// 実行時にコンパイルする
bool compile_shader(const ShaderVariant& variant, Microsoft::WRL::ComPtr<ID3DBlob>& out, std::wstring& error);

}  // namespace text3d::win
