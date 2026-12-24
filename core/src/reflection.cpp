#include "text3d/reflection.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

float smooth(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

}  // namespace

ReflectionQuality reflection_quality(int level, bool moving, bool single) {
    ReflectionQuality q;
    if (level >= kReflectionHigh) {
        q = {16, 4, 8, 6, 0.05f};
    } else {
        q = {4, 2, 3, 4, 0.3f};
    }
    if (single) {
        q.samples = q.enough = q.rough = 1;
    } else if (moving) {
        q = {2, 1, 1, 3, 1.0f};
    }
    return q;
}

bool reflects_objects(const PbrMaterial& m) {
    switch (m.shader) {
        case ShaderType::Velvet:    // 映り込まない
        case ShaderType::Toon:      // 段に分ける前の光を環境から読む
        case ShaderType::Halftone:
        case ShaderType::Flat:
            return false;
        case ShaderType::Clearcoat:  // 膜の粗さは別
            return true;
        default:
            break;
    }
    return m.roughness < kReflectionRough || m.textures != 0;
}

float reflection_share(float reflected, float diffuse, float roughness) {
    const float seen = smooth(0.5f, 1.0f, reflected / (0.012f + 0.25f * roughness * roughness + 0.1f * diffuse));
    return seen * (1.0f - smooth(kReflectionRoughFade, kReflectionRough, roughness));
}

ReflectionSample reflection_sample(int sample, int samples, int x, int y, float apart) {
    const auto frac = [](float v) { return v - std::floor(v); };
    const float i = static_cast<float>(sample);
    ReflectionSample s;
    if (samples > 1) s.shift = {frac(0.65f + i * 0.7548776662f) - 0.5f, frac(0.65f + i * 0.5698402910f) - 0.5f};
    // 4×4 画素で、広がりを 16 に分けたずれを 1 つずつ受け持つ (隣どうしは離れたずれになる)
    const float a = (static_cast<float>((x + 2 * y) & 3) + 0.5f) * 0.25f, b = (static_cast<float>((2 * x + y) & 3) + 0.5f) * 0.25f;
    s.lobe = {frac(0.5f + (a - 0.5f) * apart + i * 0.7548776662f), frac(0.5f + (b - 0.5f) * apart + i * 0.5698402910f)};
    return s;
}

float reflection_apart(float roughness, float pixel, float turn) {
    if (roughness < kReflectionMirror) return 0.0f;
    return std::clamp(2.0f * roughness * roughness / std::max(pixel + 2.0f * turn, 1e-6f) - 0.5f, 0.0f, 1.0f);
}

float reflection_blur(float distance, float depth, float roughness, float pixel, float turn) {
    return distance * roughness * roughness / std::max((depth + distance) * pixel + 2.0f * distance * turn, 1e-6f);
}

float reflection_weight(float turn, float gap, float away, float roughness, float blur, bool second) {
    const float use = std::clamp(second ? blur * 0.2f - 0.8f : blur * 2.0f - 0.5f, 0.0f, 1.0f);
    if (use <= 0.0f) return 0.0f;
    const float a = turn / (0.02f + 0.5f * roughness * roughness), b = second ? away / (0.4f * blur) : 0.0f;
    return std::exp(-0.5f * (a * a + b * b) - gap * gap) * use;
}

}  // namespace text3d
