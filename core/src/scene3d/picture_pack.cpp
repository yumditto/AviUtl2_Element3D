#include "scene3d/picture_pack.hpp"

#include <emmintrin.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "text3d/parallel.hpp"

namespace scene3d {

namespace {

constexpr int kBlock = 16;      // 一緒に詰める画素の数 (SSE2 の幅)
constexpr int kBandRows = 64;   // 1 つの帯の行数

__m128i load(const std::uint8_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
void store(std::uint8_t* p, __m128i v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); }

// 行の始めに書く印
enum RowMode : std::uint8_t { kFromUp = 0, kFromLeft = 1, kFlat = 2 };  // kFlat は足し合わせる (差が全部 0)

// 符号付きの差を、0 に近いほど小さい値に (0, -1, 1, -2, 2 … → 0, 1, 2, 3, 4 …)
__m128i zigzag(__m128i d) { return _mm_xor_si128(_mm_add_epi8(d, d), _mm_cmplt_epi8(d, _mm_setzero_si128())); }
__m128i unzigzag(__m128i z) {
    const __m128i one = _mm_set1_epi8(1);
    const __m128i odd = _mm_cmpeq_epi8(_mm_and_si128(z, one), one);
    return _mm_xor_si128(_mm_and_si128(_mm_srli_epi16(z, 1), _mm_set1_epi8(0x7f)), odd);
}

// 16 個の値を表すのに要るビット数 (0〜8)
int bits_of(__m128i z) {
    alignas(16) std::uint64_t q[2];
    _mm_store_si128(reinterpret_cast<__m128i*>(q), z);
    std::uint64_t all = q[0] | q[1];
    all |= all >> 32;
    all |= all >> 16;
    all |= all >> 8;
    int n = 0;
    for (unsigned v = static_cast<unsigned>(all & 0xff); v; v >>= 1) ++n;
    return n;
}

// 16 個の値の下の bits ビットを並べる (bits × 2 バイト)。4・2・1 ビットの組に分け、それぞれ 8・4・2 バイトに詰める
void put_bits(std::uint8_t*& out, __m128i v, int bits) {
    if (bits == 8) {
        store(out, v);
        out += 16;
        return;
    }
    if (bits & 4) {
        __m128i a = _mm_and_si128(v, _mm_set1_epi8(15));
        a = _mm_and_si128(_mm_or_si128(a, _mm_srli_epi16(a, 4)), _mm_set1_epi16(0xff));
        _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_packus_epi16(a, a));
        out += 8;
        v = _mm_and_si128(_mm_srli_epi16(v, 4), _mm_set1_epi8(15));
    }
    if (bits & 2) {
        __m128i a = _mm_and_si128(v, _mm_set1_epi8(3));
        a = _mm_and_si128(_mm_or_si128(a, _mm_srli_epi16(a, 6)), _mm_set1_epi16(15));
        a = _mm_and_si128(_mm_or_si128(a, _mm_srli_epi32(a, 12)), _mm_set1_epi32(0xff));
        a = _mm_packs_epi32(a, a);
        const int four = _mm_cvtsi128_si32(_mm_packus_epi16(a, a));
        std::memcpy(out, &four, 4);
        out += 4;
        v = _mm_and_si128(_mm_srli_epi16(v, 2), _mm_set1_epi8(63));
    }
    if (bits & 1) {
        const auto two = static_cast<std::uint16_t>(_mm_movemask_epi8(_mm_slli_epi16(v, 7)));
        std::memcpy(out, &two, 2);
        out += 2;
    }
}
__m128i get_bits(const std::uint8_t*& in, int bits) {
    if (bits == 8) {
        const __m128i v = load(in);
        in += 16;
        return v;
    }
    __m128i r = _mm_setzero_si128();
    int shift = 0;
    if (bits & 4) {
        __m128i a = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in));
        in += 8;
        a = _mm_unpacklo_epi8(a, _mm_srli_epi16(a, 4));
        r = _mm_and_si128(a, _mm_set1_epi8(15));
        shift = 4;
    }
    if (bits & 2) {
        int four = 0;
        std::memcpy(&four, in, 4);
        in += 4;
        __m128i a = _mm_cvtsi32_si128(four);
        a = _mm_unpacklo_epi8(a, _mm_srli_epi16(a, 4));
        a = _mm_unpacklo_epi8(a, _mm_srli_epi16(a, 2));
        r = _mm_or_si128(r, _mm_sll_epi16(_mm_and_si128(a, _mm_set1_epi8(3)), _mm_cvtsi32_si128(shift)));
        shift += 2;
    }
    if (bits & 1) {
        std::uint16_t two = 0;
        std::memcpy(&two, in, 2);
        in += 2;
        __m128i a = _mm_cvtsi32_si128(two);
        a = _mm_unpacklo_epi8(a, a);
        a = _mm_unpacklo_epi16(a, a);
        a = _mm_unpacklo_epi32(a, a);
        const __m128i each = _mm_set1_epi64x(static_cast<long long>(0x8040201008040201ull));
        a = _mm_and_si128(_mm_cmpeq_epi8(_mm_and_si128(a, each), each), _mm_set1_epi8(1));
        r = _mm_or_si128(r, _mm_sll_epi16(a, _mm_cvtsi32_si128(shift)));
    }
    return r;
}

// 1 行分の面 (B・G・R・α)。前の行と交互に使う。左の画素を読めるよう、前に 16 バイト空ける
struct Planes {
    explicit Planes(int width, int channels)
        : wide((width + kBlock - 1) / kBlock * kBlock), step(static_cast<std::size_t>(wide) + 2 * kBlock), data(step * static_cast<std::size_t>(channels) * 2) {
        for (std::size_t c = 0; c < static_cast<std::size_t>(channels); ++c) {
            now[c] = data.data() + step * c * 2 + kBlock;
            before[c] = now[c] + step;
        }
    }
    void next_row() { std::swap(now, before); }
    int wide;  // 16 の倍数に切り上げた幅
    std::size_t step;
    std::vector<std::uint8_t> data;
    std::array<std::uint8_t*, 4> now{}, before{};
};

// 1 行を面に分ける・戻す (channels ごと)
void split_two(const std::uint8_t* p, int width, const std::array<std::uint8_t*, 4>& to) {
    int x = 0;
    for (; x + kBlock <= width; x += kBlock) {
        const __m128i low = _mm_set1_epi16(0xff), a = load(p + x * 2), b = load(p + x * 2 + 16);
        store(to[0] + x, _mm_packus_epi16(_mm_and_si128(a, low), _mm_and_si128(b, low)));
        store(to[1] + x, _mm_packus_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8)));
    }
    for (; x < width; ++x) {
        for (std::size_t c = 0; c < 2; ++c) to[c][x] = p[static_cast<std::size_t>(x) * 2 + c];
    }
}
void join_two(const std::array<std::uint8_t*, 4>& from, int width, std::uint8_t* p) {
    int x = 0;
    for (; x + kBlock <= width; x += kBlock) {
        const __m128i a = load(from[0] + x), b = load(from[1] + x);
        store(p + x * 2, _mm_unpacklo_epi8(a, b));
        store(p + x * 2 + 16, _mm_unpackhi_epi8(a, b));
    }
    for (; x < width; ++x) {
        for (std::size_t c = 0; c < 2; ++c) p[static_cast<std::size_t>(x) * 2 + c] = from[c][x];
    }
}
void split_four(const std::uint8_t* p, int width, const std::array<std::uint8_t*, 4>& to) {
    const __m128i low = _mm_set1_epi16(0xff);
    int x = 0;
    for (; x + kBlock <= width; x += kBlock) {
        const __m128i a = load(p + x * 4), b = load(p + x * 4 + 16), c = load(p + x * 4 + 32), d = load(p + x * 4 + 48);
        const __m128i br0 = _mm_packus_epi16(_mm_and_si128(a, low), _mm_and_si128(b, low));
        const __m128i br1 = _mm_packus_epi16(_mm_and_si128(c, low), _mm_and_si128(d, low));
        const __m128i ga0 = _mm_packus_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8));
        const __m128i ga1 = _mm_packus_epi16(_mm_srli_epi16(c, 8), _mm_srli_epi16(d, 8));
        store(to[0] + x, _mm_packus_epi16(_mm_and_si128(br0, low), _mm_and_si128(br1, low)));
        store(to[2] + x, _mm_packus_epi16(_mm_srli_epi16(br0, 8), _mm_srli_epi16(br1, 8)));
        store(to[1] + x, _mm_packus_epi16(_mm_and_si128(ga0, low), _mm_and_si128(ga1, low)));
        store(to[3] + x, _mm_packus_epi16(_mm_srli_epi16(ga0, 8), _mm_srli_epi16(ga1, 8)));
    }
    for (; x < width; ++x) {
        for (std::size_t c = 0; c < 4; ++c) to[c][x] = p[static_cast<std::size_t>(x) * 4 + c];
    }
}
void join_four(const std::array<const std::uint8_t*, 4>& from, int width, std::uint8_t* p) {
    int x = 0;
    for (; x + kBlock <= width; x += kBlock) {
        const __m128i b = load(from[0] + x), g = load(from[1] + x), r = load(from[2] + x), a = load(from[3] + x);
        const __m128i bg0 = _mm_unpacklo_epi8(b, g), bg1 = _mm_unpackhi_epi8(b, g), ra0 = _mm_unpacklo_epi8(r, a), ra1 = _mm_unpackhi_epi8(r, a);
        store(p + x * 4, _mm_unpacklo_epi16(bg0, ra0));
        store(p + x * 4 + 16, _mm_unpackhi_epi16(bg0, ra0));
        store(p + x * 4 + 32, _mm_unpacklo_epi16(bg1, ra1));
        store(p + x * 4 + 48, _mm_unpackhi_epi16(bg1, ra1));
    }
    for (; x < width; ++x) {
        for (std::size_t c = 0; c < 4; ++c) p[static_cast<std::size_t>(x) * 4 + c] = from[c][x];
    }
}

// 1 行・1 面を詰める。上との差と左との差のうち、小さくなる方を使う
void pack_row(const std::uint8_t* now, const std::uint8_t* before, int blocks, std::array<std::vector<std::uint8_t>, 2>& widths, std::uint8_t*& out) {
    std::array<int, 2> cost{};
    for (int k = 0; k < blocks; ++k) {
        const __m128i v = load(now + k * kBlock);
        const int up = bits_of(zigzag(_mm_sub_epi8(v, load(before + k * kBlock))));
        const int left = bits_of(zigzag(_mm_sub_epi8(v, load(now + k * kBlock - 1))));
        widths[0][static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(up);
        widths[1][static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(left);
        cost[0] += up;
        cost[1] += left;
    }
    const std::uint8_t mode = cost[1] < cost[0] ? kFromLeft : kFromUp;
    if (cost[mode] == 0) {
        *out++ = static_cast<std::uint8_t>(mode | kFlat);
        return;
    }
    *out++ = mode;
    const std::vector<std::uint8_t>& w = widths[mode];
    for (std::size_t k = 0; k < static_cast<std::size_t>(blocks); k += 2) {
        const int second = k + 1 < static_cast<std::size_t>(blocks) ? w[k + 1] : 0;
        *out++ = static_cast<std::uint8_t>(w[k] | second << 4);
    }
    for (int k = 0; k < blocks; ++k) {
        const int bits = w[static_cast<std::size_t>(k)];
        if (bits == 0) continue;
        const __m128i from = load(mode == kFromLeft ? now + k * kBlock - 1 : before + k * kBlock);
        put_bits(out, zigzag(_mm_sub_epi8(load(now + k * kBlock), from)), bits);
    }
}
void unpack_row(const std::uint8_t*& in, const std::uint8_t* before, int blocks, std::uint8_t* now) {
    const std::uint8_t mode = *in++;
    const std::uint8_t* const widths = in;
    const bool flat = (mode & kFlat) != 0;
    if (!flat) in += (blocks + 1) / 2;
    const auto bits_at = [&](int k) { return flat ? 0 : (widths[k >> 1] >> ((k & 1) * 4)) & 15; };
    if ((mode & kFromLeft) == 0) {
        for (int k = 0; k < blocks; ++k) {
            const int bits = bits_at(k);
            const __m128i up = load(before + k * kBlock);
            store(now + k * kBlock, bits ? _mm_add_epi8(unzigzag(get_bits(in, bits)), up) : up);
        }
        return;
    }
    __m128i left = _mm_setzero_si128();  // 全部の要素が、左の組の最後の値
    for (int k = 0; k < blocks; ++k) {
        const int bits = bits_at(k);
        __m128i v = left;
        if (bits) {
            // 差を左から足し合わせる
            v = unzigzag(get_bits(in, bits));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 1));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 2));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 4));
            v = _mm_add_epi8(v, _mm_slli_si128(v, 8));
            v = _mm_add_epi8(v, left);
            left = _mm_srli_si128(v, 15);
            left = _mm_unpacklo_epi8(left, left);
            left = _mm_shufflelo_epi16(left, 0);
            left = _mm_unpacklo_epi64(left, left);
        }
        store(now + k * kBlock, v);
    }
}

// 色の似た面をそろえる: B と R は G との差で持つ
void sub_green(Planes& p) {
    for (int x = 0; x < p.wide; x += kBlock) {
        const __m128i g = load(p.now[1] + x);
        for (const std::size_t c : {std::size_t{0}, std::size_t{2}}) store(p.now[c] + x, _mm_sub_epi8(load(p.now[c] + x), g));
    }
}

}  // namespace

PackedPicture pack_picture(const std::uint8_t* pixels, int width, int height, int channels, std::size_t pitch) {
    PackedPicture out;
    if (!pixels || width <= 0 || height <= 0 || (channels != 2 && channels != 4)) return out;
    if (pitch < static_cast<std::size_t>(width) * static_cast<std::size_t>(channels)) return out;
    out.width = width;
    out.height = height;
    out.channels = channels;
    Planes planes(width, channels);
    const int blocks = planes.wide / kBlock;
    std::array<std::vector<std::uint8_t>, 2> widths;
    for (std::vector<std::uint8_t>& w : widths) w.resize(static_cast<std::size_t>(blocks));
    // 一番大きくなったとき (差が全部 8 ビット) の大きさ
    const std::size_t row_most = (1 + static_cast<std::size_t>(blocks + 1) / 2 + static_cast<std::size_t>(planes.wide)) * static_cast<std::size_t>(channels);
    std::vector<std::uint8_t> band(row_most * kBandRows);
    for (int top = 0; top < height; top += kBandRows) {
        std::fill(planes.data.begin(), planes.data.end(), std::uint8_t{0});
        std::uint8_t* at = band.data();
        for (int y = top; y < std::min(top + kBandRows, height); ++y) {
            const std::uint8_t* row = pixels + static_cast<std::size_t>(y) * pitch;
            if (channels == 4) split_four(row, width, planes.now);
            else split_two(row, width, planes.now);
            for (std::size_t c = 0; c < static_cast<std::size_t>(channels); ++c) {
                std::fill(planes.now[c] + width, planes.now[c] + planes.wide, planes.now[c][width - 1]);
            }
            if (channels == 4) sub_green(planes);
            for (std::size_t c = 0; c < static_cast<std::size_t>(channels); ++c) pack_row(planes.now[c], planes.before[c], blocks, widths, at);
            planes.next_row();
        }
        out.bands.push_back(out.bytes.size());
        out.bytes.insert(out.bytes.end(), band.data(), at);
    }
    out.bytes.shrink_to_fit();
    return out;
}

void unpack_picture(const PackedPicture& packed, std::uint8_t* pixels, std::size_t pitch) {
    if (packed.empty() || !pixels) return;
    text3d::parallel_for(packed.bands.size(), [&](std::size_t i) {
        Planes planes(packed.width, packed.channels);
        const int blocks = planes.wide / kBlock;
        std::vector<std::uint8_t> blue(static_cast<std::size_t>(planes.wide)), red(blue.size());
        const std::uint8_t* in = packed.bytes.data() + packed.bands[i];
        const int top = static_cast<int>(i) * kBandRows;
        for (int y = top; y < std::min(top + kBandRows, packed.height); ++y) {
            for (std::size_t c = 0; c < static_cast<std::size_t>(packed.channels); ++c) unpack_row(in, planes.before[c], blocks, planes.now[c]);
            std::uint8_t* row = pixels + static_cast<std::size_t>(y) * pitch;
            if (packed.channels == 4) {
                for (int x = 0; x < planes.wide; x += kBlock) {
                    const __m128i g = load(planes.now[1] + x);
                    store(blue.data() + x, _mm_add_epi8(load(planes.now[0] + x), g));
                    store(red.data() + x, _mm_add_epi8(load(planes.now[2] + x), g));
                }
                join_four({blue.data(), planes.now[1], red.data(), planes.now[3]}, packed.width, row);
            } else {
                join_two(planes.now, packed.width, row);
            }
            planes.next_row();
        }
    });
}

}  // namespace scene3d
