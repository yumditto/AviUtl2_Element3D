#pragma once
// 質感のテクスチャの読み込みと作り置き (M1-5。docs/m1-material-design.md 5.4・4.8)
//
// - 画像を読んで縮小版 (ミップ) まで作る所 (CPU) はプロセスで共有し、GPU のテクスチャはデバイスごとに 1 つ持つ
//   (エディタと本体は別のデバイス。エディタの視点とサムネイルは同じデバイスなので共有する)。
// - 鍵 = パス (モデルに埋め込まれた画像ならその番号も)・更新日時・大きさ・使い方 (TextureUse)。ファイルを書き換えると読み直す (確かめるのは 1 秒に 1 回まで)。
// - しばらく使わない画像は捨てる。GPU の合計が上限を超えたら、今使っていないものを古い順に捨てる。
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "image_file.hpp"
#include "text3d/image_mips.hpp"
#include "text3d/parallax.hpp"
#include "text3d/texture_map.hpp"

namespace text3d::win {

inline constexpr std::size_t kTextureGpuLimit = std::size_t{1} << 30;    // GPU の合計の上限 (1 デバイスあたり)
inline constexpr std::size_t kTextureCpuLimit = std::size_t{256} << 20;  // 読んだ画素の作り置きの上限 (プロセス全体)
inline constexpr double kTextureKeepSeconds = 10.0;                      // 使わなくなってから捨てるまで

inline constexpr int kBackdropWidth = 8192;  // 背景に描く景色の横の上限 (これより大きな画像は縮めながら読む)

// 画像の使い方。同じファイルでも別のテクスチャになる
enum class TextureUse {
    Data,      // 数値 (リニア)
    Color,     // 色 (sRGB)
    Backdrop,  // 背景に描く景色 (M2-20。環境と同じ読み方で、細かさは画像のまま。1 画素 4 バイトの RGB9E5)
};
struct DecodedTexture;  // 読んだ画素 (texture_cache.cpp)
struct TextureRequest {
    std::vector<std::wstring> paths;  // 探す順 (最初に見つかったもの)
    bool color = true;                // 色 (sRGB) か、データ (リニア) か
    int image = -1;                   // 0 以上なら、paths はモデルで、その中のこの番号の画像 (M1-9)
    bool backdrop = false;            // 背景に描く景色 (color は見ない)
    int max_size = 0;                 // 0 より大きければ、縦横がこれ以下になる段まで縮めたもの (一覧の小さな絵用。M2-71)
    // preload_texture で先に読んだもの。あれば、ファイルを探さず・読まずに使う
    FileStamp known{};
    std::shared_ptr<const DecodedTexture> pixels{};

    TextureUse use() const { return backdrop ? TextureUse::Backdrop : color ? TextureUse::Color : TextureUse::Data; }
};
struct TextureResult {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;  // 読めなければ null
    std::wstring error;                                    // その理由
    // エディタのスロットに出す小さな絵 (長い辺 128px まで。色はそのままの 8 ビット) と、元の大きさ
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> thumb;
    UINT width = 0, height = 0;
    ChannelRanges ranges{};  // チャンネルごとの値の範囲 (データの画像だけ。高さの画像で使う。M1-11)
    Texel average;           // 画像全体の平均 (色はリニア。M2-34)
};
struct TextureStats {
    int decoded = 0;       // 今回ファイルから読んだ数
    int uploaded = 0;      // 今回 GPU へ送った数
    double load_ms = 0.0;  // その時間
};

// 高さの画像の画素 (形を彫るのに使う。M2-29)。GPU へ送る縮小版と同じ画素から、使うチャンネルだけを取り出したもの
struct HeightPixels {
    int width = 0, height = 0;
    std::vector<float> values;  // 裏返した後の値 (0〜1)。行優先
    HeightRange range;          // 縮める前の画像の値の範囲 (裏返した後)
    std::uint64_t id = 0;       // 中身ごとに違う番号 (プロセスの中で)
};
// request (color = false) の画像を、縦横が max_size 以下になる段まで縮めて返す。読めなければ null。
// 同じ頼みの結果はしばらく持つ。ファイルを書き換えると読み直す (確かめるのは 1 秒に 1 回まで)。スレッド安全
std::shared_ptr<const HeightPixels> load_height_pixels(const TextureRequest& request, int channel, bool invert, int max_size);

// request のファイルを探して読み、known と pixels に入れる (読めなければ理由は get の結果に出る)。
// 画面のスレッドを止めないように、裏のスレッドで先に読むとき用。スレッド安全
void preload_texture(TextureRequest& request);

class TextureCache {
public:
    explicit TextureCache(ID3D11Device* device) : device_(device) {}
    // そのデバイスの作り置き (最後の持ち主が放すと消える)
    static std::shared_ptr<TextureCache> for_device(ID3D11Device* device);

    // requests と同じ並びの結果。無いものは読む (何枚もあれば CPU のコアに分けて読む)。スレッド安全
    std::vector<TextureResult> get(std::span<const TextureRequest> requests, TextureStats& stats);
    // 読み直すたびに増える番号 (ファイルが書き換わったのに気付いて描き直すため)
    std::uint64_t revision() const { return revision_.load(); }

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        FileStamp stamp;
        TextureResult result;
        std::size_t bytes = 0;
        Clock::time_point used;
    };
    struct Checked {
        bool exists = false;
        FileStamp stamp;
        Clock::time_point at;
    };
    const Checked& check(const std::wstring& path, Clock::time_point now);
    void trim(Clock::time_point now);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::mutex mutex_;
    std::atomic<std::uint64_t> revision_{0};
    std::map<std::tuple<std::wstring, int, TextureUse, int>, Entry> entries_;  // (パス, 埋め込みの画像の番号, 使い方, max_size) → テクスチャ
    std::unordered_map<std::wstring, Checked> checked_;
};

}  // namespace text3d::win
