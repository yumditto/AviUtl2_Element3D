#include "text3d/half.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace text3d {

std::uint16_t float_to_half(float value) {
    std::uint32_t f;
    std::memcpy(&f, &value, sizeof f);
    const std::uint32_t sign = (f >> 16) & 0x8000u;
    const std::uint32_t abs = f & 0x7fffffffu;

    if (abs >= 0x7f800000u) {  // 無限大・NaN
        const std::uint32_t nan = abs > 0x7f800000u ? (0x200u | ((abs >> 13) & 0x3ffu)) : 0u;
        return static_cast<std::uint16_t>(sign | 0x7c00u | nan);
    }
    if (abs >= 0x477ff000u) return static_cast<std::uint16_t>(sign | 0x7c00u);  // 65520 以上は無限大へ丸まる
    if (abs < 0x38800000u) {                                                   // 半精度の非正規化数か 0
        if (abs < 0x33000000u) return static_cast<std::uint16_t>(sign);        // 2^-25 未満は 0
        const std::uint32_t exp = abs >> 23;
        const std::uint32_t mant = (abs & 0x7fffffu) | 0x800000u;
        const std::uint32_t shift = 126u - exp;  // 14〜24
        std::uint32_t h = mant >> shift;
        const std::uint32_t rest = mant & ((1u << shift) - 1u);
        const std::uint32_t half_way = 1u << (shift - 1u);
        if (rest > half_way || (rest == half_way && (h & 1u))) ++h;
        return static_cast<std::uint16_t>(sign | h);
    }
    // 正規化数: 指数を付け替え、下位 13 ビットを最近接偶数で丸める (繰り上がりで指数が増えてもよい)
    std::uint32_t h = ((abs - 0x38000000u) >> 13);
    const std::uint32_t rest = abs & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (h & 1u))) ++h;
    return static_cast<std::uint16_t>(sign | h);
}

float half_to_float(std::uint16_t bits) {
    const std::uint32_t sign = static_cast<std::uint32_t>(bits & 0x8000u) << 16;
    std::uint32_t exp = (bits >> 10) & 0x1fu;
    std::uint32_t mant = bits & 0x3ffu;
    std::uint32_t f;
    if (exp == 0) {
        if (mant == 0) {
            f = sign;
        } else {  // 非正規化数を正規化する
            exp = 127 - 15 + 1;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3ffu;
            f = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        f = sign | 0x7f800000u | (mant << 13);
    } else {
        f = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float out;
    std::memcpy(&out, &f, sizeof out);
    return out;
}

Vec3 fit_half_range(Vec3 c) {
    // max(0, NaN) は 0 (比較が偽になるので左を返す)。無限大も割れるよう、先に有限の大きな値にする
    const auto finite = [](float v) { return std::min(std::max(0.0f, v), 1e30f); };
    c = {finite(c.x), finite(c.y), finite(c.z)};
    const float peak = std::max(c.x, std::max(c.y, c.z));
    if (peak <= kHalfMax) return c;
    const float k = kHalfMax / peak;
    return {std::min(c.x * k, kHalfMax), std::min(c.y * k, kHalfMax), std::min(c.z * k, kHalfMax)};
}

std::uint32_t pack_rgb9e5(Vec3 c) {
    constexpr float kMax = 65408.0f;  // 511/512 × 2^16
    c = fit_half_range(c);
    c = {std::min(c.x, kMax), std::min(c.y, kMax), std::min(c.z, kMax)};
    const float peak = std::max(c.x, std::max(c.y, c.z));
    if (peak < 0x1p-25f) return 0;  // 一番小さな値の半分より小さい
    int e = std::max(std::ilogb(peak), -16) + 1;
    float scale = std::ldexp(1.0f, 9 - e);
    if (std::floor(peak * scale + 0.5f) >= 512.0f) {  // 丸めで桁が上がる
        ++e;
        scale *= 0.5f;
    }
    const auto bits = [scale](float v) { return static_cast<std::uint32_t>(v * scale + 0.5f); };
    return bits(c.x) | (bits(c.y) << 9) | (bits(c.z) << 18) | (static_cast<std::uint32_t>(e + 15) << 27);
}

Vec3 unpack_rgb9e5(std::uint32_t bits) {
    const float scale = std::ldexp(1.0f, static_cast<int>(bits >> 27) - 15 - 9);
    return {static_cast<float>(bits & 0x1ffu) * scale, static_cast<float>((bits >> 9) & 0x1ffu) * scale,
            static_cast<float>((bits >> 18) & 0x1ffu) * scale};
}

}  // namespace text3d
