#pragma once
// 3Dシーン core: 一覧の小さな絵をファイルに残す (M2-71)
//
// 作るのに時間の掛かる絵 (大きな HDR・モデル・PBR セット) を、次に開いたときにすぐ出すため。1 枚 1 ファイル。
// 鍵には、絵が変わる物 (元のファイルの場所・更新日時・大きさ・絵の作り方の版) を全部入れる。合わなければ作り直す。
// 合計が上限を超えたら、しばらく使っていないものから消す。スレッド安全。
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "text3d/image_mips.hpp"

namespace scene3d {

class ThumbCache {
public:
    static constexpr std::uint64_t kLimit = std::uint64_t{200} << 20;  // 合計のバイト数
    // folder: 置き場所 (絶対パス。無ければ作る)。空なら何も残さない
    explicit ThumbCache(std::string folder = {}, std::uint64_t limit = kLimit) : folder_(std::move(folder)), limit_(limit) {}
    // 無い・壊れている・鍵が違えば nullopt
    std::optional<text3d::Rgba8Image> load(std::string_view key);
    // 書けなくても構わない (次も作り直すだけ)
    void store(std::string_view key, const text3d::Rgba8Image& image);

private:
    void trim();

    std::string folder_;
    std::uint64_t limit_;
    std::mutex mutex_;
    std::optional<std::uint64_t> total_;  // 今のバイト数 (初めて書くときに数える)
};

}  // namespace scene3d
