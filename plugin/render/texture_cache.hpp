#pragma once
// 質感のテクスチャの読み込みと作り置き (M1-5。docs/m1-material-design.md 5.4・4.8)
//
// - 画像を読んで縮小版 (ミップ) まで作る所 (CPU) はプロセスで共有し、GPU のテクスチャはデバイスごとに 1 つ持つ
//   (エディタと本体は別のデバイス。エディタの視点とサムネイルは同じデバイスなので共有する)。
// - 鍵 = パス (モデルに埋め込まれた画像ならその番号も)・更新日時・大きさ・使い方 (色 / データ)。ファイルを書き換えると読み直す (確かめるのは 1 秒に 1 回まで)。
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

namespace text3d::win {

inline constexpr std::size_t kTextureGpuLimit = std::size_t{1} << 30;    // GPU の合計の上限 (1 デバイスあたり)
inline constexpr std::size_t kTextureCpuLimit = std::size_t{256} << 20;  // 読んだ画素の作り置きの上限 (プロセス全体)
inline constexpr double kTextureKeepSeconds = 10.0;                      // 使わなくなってから捨てるまで

struct TextureRequest {
    std::vector<std::wstring> paths;  // 探す順 (最初に見つかったもの)
    bool color = true;                // 色 (sRGB) か、データ (リニア) か
    int image = -1;                   // 0 以上なら、paths はモデルで、その中のこの番号の画像 (M1-9)
};
struct TextureResult {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;  // 読めなければ null
    std::wstring error;                                    // その理由
    // エディタのスロットに出す小さな絵 (長い辺 128px まで。色はそのままの 8 ビット) と、元の大きさ
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> thumb;
    UINT width = 0, height = 0;
    ChannelRanges ranges{};  // チャンネルごとの値の範囲 (データの画像だけ。高さの画像で使う。M1-11)
};
struct TextureStats {
    int decoded = 0;       // 今回ファイルから読んだ数
    int uploaded = 0;      // 今回 GPU へ送った数
    double load_ms = 0.0;  // その時間
};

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
    std::map<std::tuple<std::wstring, int, bool>, Entry> entries_;  // (パス, 埋め込みの画像の番号, 色か) → テクスチャ
    std::unordered_map<std::wstring, Checked> checked_;
};

}  // namespace text3d::win
