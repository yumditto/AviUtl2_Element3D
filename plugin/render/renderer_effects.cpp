// 描画 (Renderer) の、文字の質感の効果 (グラデーション・シャイン・模様・溝など): 物ごとの値を、同じ中身は 1 つにまとめて GPU に置く
// (M2-79。docs/m3-text.md)
//   - 描くとき (見えている面) は、描く文字の組の cbuffer (b11) を置く。中身が前のフレームと同じ組は送り直さない
//   - 光線の先 (映り込み・クリスタル・集光模様・レイトレーシング) は、当たった物の番号で、全部の組を並べた表 (t37・t38) を引く
#include "renderer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace text3d::win {

namespace {

constexpr std::uint64_t kEffectsKeepRenders = 60;  // 使わなくなった組を捨てるまでの、render の回数

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

void put3(float (&out)[3], Vec3 v) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}
void put_stops(float (&out)[kMaxGradientStops][4], const ColorGradient& g) {
    for (int k = 0; k < std::min(g.count, kMaxGradientStops); ++k) {
        const GradientStop& st = g.stops[static_cast<std::size_t>(k)];
        out[k][0] = st.color.x;
        out[k][1] = st.color.y;
        out[k][2] = st.color.z;
        out[k][3] = st.position;
    }
}

// 効果 1 組を GPU へ渡す形にする。使わない効果は 0 のままにして、形で決まる値だけが違う文字も同じ組にまとめる
GpuEffectSet to_gpu_set(const TextEffectParams& p) {
    GpuEffectSet out{};
    GpuTextEffects& c = out.text;
    if (p.shine.strength > 0.0f) {
        const Vec2 dir = shine_direction(p.shine.angle_deg);
        c.shine_dir[0] = dir.x;
        c.shine_dir[1] = dir.y;
        c.shine_center = p.shine_center;
        c.shine_width = p.shine.width;
        put3(c.shine_color, p.shine.color);
        c.shine_softness = p.shine.softness;
        c.shine_strength = p.shine.strength;
        c.shine_mask = p.shine.slot_mask;
    }
    for (std::size_t k = 0; k < p.patterns.size(); ++k) {
        const SurfacePattern& pat = p.patterns[k];
        if (pat.type == PatternType::None) continue;
        GpuPattern& g = c.patterns[k];
        g.type = static_cast<std::uint32_t>(pat.type);
        g.mask = pat.slot_mask;
        g.strength = std::clamp(pat.strength, 0.0f, 1.0f);
        g.scale = std::isfinite(pat.scale) ? std::max(pat.scale, 0.1f) : 1.0f;
        put3(g.color, pat.color);
        g.angle = finite_or(pat.angle_deg, 0.0f);
    }
    if (ColorGradient grad = p.gradient; grad.enabled && grad.count > 0) {
        sort_gradient_stops(grad);
        c.grad_count = static_cast<std::uint32_t>(grad.count);
        put_stops(c.grad_stops, grad);
        const Vec2 dir = gradient_direction(grad.angle_deg);
        c.grad_dir[0] = dir.x;
        c.grad_dir[1] = dir.y;
        GradientSet set;
        set.text = grad;
        set.borders = p.border_gradients;
        c.grad_mask = text_gradient_mask(set);  // 自分のグラデーションを持つ縁取りの面は除く
        c.grad_range = grad.range == GradientRange::PerGlyph ? 1u : 0u;
        if (c.grad_range == 0u) {
            c.grad_whole[0] = p.gradient_lo.x;
            c.grad_whole[1] = p.gradient_lo.y;
            c.grad_whole[2] = p.gradient_hi.x;
            c.grad_whole[3] = p.gradient_hi.y;
        }
        c.grad_blend = grad.blend == GradientBlend::Replace ? 1u : 0u;
    }
    for (std::size_t l = 0; l < p.border_gradients.size(); ++l) {
        ColorGradient bg = p.border_gradients[l];
        if (!bg.enabled || bg.count <= 0) continue;
        sort_gradient_stops(bg);
        c.bgrad_info[l][0] = static_cast<std::uint32_t>(bg.count);
        c.bgrad_info[l][1] = bg.slot_mask;
        c.bgrad_info[l][2] = bg.blend == GradientBlend::Replace ? 1u : 0u;
        const float glow = std::max(finite_or(p.border_glow[l], 0.0f), 0.0f);
        std::memcpy(&c.bgrad_info[l][3], &glow, sizeof(float));
        put_stops(c.bgrad_stops[l], bg);
        const Vec2 dir = gradient_direction(bg.angle_deg);
        c.bgrad_dir[l][0] = dir.x;
        c.bgrad_dir[l][1] = dir.y;
        c.bgrad_box[l][0] = p.border_gradient_lo[l].x;
        c.bgrad_box[l][1] = p.border_gradient_lo[l].y;
        c.bgrad_box[l][2] = p.border_gradient_hi[l].x;
        c.bgrad_box[l][3] = p.border_gradient_hi[l].y;
    }
    if (const IridescenceParams& ip = p.iridescence; ip.strength > 0.0f) {
        c.iri_strength = std::isfinite(ip.strength) ? std::min(ip.strength, 1.0f) : 0.0f;
        c.iri_thickness = std::isfinite(ip.thickness) ? std::max(ip.thickness, 0.0f) : 400.0f;
        c.iri_variation = std::isfinite(ip.variation) ? std::clamp(ip.variation, 0.0f, 1.0f) : 0.0f;
        c.iri_scale = std::isfinite(ip.scale) ? std::max(ip.scale, 1.0f) : 60.0f;
        c.iri_mask = ip.slot_mask;
    }
    if (const TextGlowParams& gp = p.text_glow; gp.strength > 0.0f) {
        c.glow_strength = std::isfinite(gp.strength) ? std::min(gp.strength, 100.0f) : 0.0f;
        put3(c.glow_color, gp.color);
        c.glow_mask = gp.slot_mask;
        c.glow_mode = gp.mode == TextGlowColor::Surface ? 1u : 0u;
    }
    for (std::size_t l = 0; l < p.side_grooves.size(); ++l) {
        const SideGrooveParams& sg = p.side_grooves[l];
        const SideGrooveInlay& inlay = p.groove_inlays[l];
        // 底の質感は、溝でなく形で作った段の帯 (kSideSegmentStepBand) も使うので、本数が 0 でも入れる
        c.groove_info[l][3] = inlay.from_inner ? 1u : 0u;
        c.groove_mats[l] = to_gpu(inlay.material);
        if (sg.count <= 0) continue;
        c.groove_info[l][0] = static_cast<std::uint32_t>(std::min(sg.count, kMaxSideGrooves));
        c.groove_info[l][1] = sg.slot_mask;
        c.groove_info[l][2] = sg.cut ? 1u : 0u;
        c.groove_shape[l][0] = std::max(finite_or(sg.width, 0.0f), 0.0f);
        c.groove_shape[l][1] = std::max(finite_or(sg.depth, 0.0f), 0.0f);
        c.groove_shape[l][2] = std::clamp(finite_or(sg.darkness, 0.0f), 0.0f, 1.0f);
        c.groove_range[l][0] = p.side_z[l].x;
        c.groove_range[l][1] = p.side_z[l].y;
    }
    if (std::any_of(p.letter_ids.begin(), p.letter_ids.end(), [](std::uint8_t id) { return id != 0; })) {
        GpuLetterEffects& e = out.letters;
        for (std::size_t k = 0; k < p.letter_materials.size(); ++k) {
            const LetterMaterial& lm = p.letter_materials[k];
            e.mats[k * 4 + 0] = to_gpu(lm.materials.front);
            e.mats[k * 4 + 1] = to_gpu(lm.materials.bevel);
            e.mats[k * 4 + 2] = to_gpu(lm.materials.side);
            e.mats[k * 4 + 3] = to_gpu(lm.materials.back);
            if (lm.gradient) e.flags[0] |= 1u << k;
        }
        const std::size_t n = std::min(p.letter_ids.size(), kMaxLetterMaterialLetters);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t id = std::min<std::uint32_t>(p.letter_ids[i], kMaxLetterMaterials);
            e.ids[i / 8] |= id << ((i % 8) * 4);
        }
    }
    return out;
}

// 中身の早見の番号 (同じかどうかは、この後で全部比べる)
std::uint64_t hash_of(const GpuEffectSet& set) {
    static_assert(sizeof(GpuEffectSet) % sizeof(std::uint64_t) == 0);
    std::uint64_t h = 0x9e3779b97f4a7c15ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(&set);
    for (std::size_t i = 0; i < sizeof(set); i += sizeof(std::uint64_t)) {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes + i, sizeof(word));
        h = (h ^ word) * 0xff51afd7ed558ccdull;
        h ^= h >> 32;
    }
    return h;
}

}  // namespace

bool Renderer::prepare_effects(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, std::vector<ItemPlan>& plans, RenderReport& report) {
    const auto put = [&](EffectSet& set, const GpuEffectSet& value, std::uint64_t hash) {
        if (!set.cb) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = sizeof(GpuEffectSet);
            d.Usage = D3D11_USAGE_DEFAULT;  // 値はめったに変わらず、何度も読む
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (const HRESULT hr = device_->CreateBuffer(&d, nullptr, &set.cb); FAILED(hr)) {
                report.error = hr_text(L"文字の効果のバッファの作成に失敗", hr);
                return false;
            }
        }
        ctx->UpdateSubresource(set.cb.Get(), 0, nullptr, &value, 0, 0);
        const auto* bytes = reinterpret_cast<const std::byte*>(&value);
        set.bytes.assign(bytes, bytes + sizeof(value));
        set.hash = hash;
        ++effects_version_;
        return true;
    };
    // [0] = 効果なし (文字でない物)
    if (effect_sets_.empty()) {
        const GpuEffectSet none = to_gpu_set(TextEffectParams{});
        if (!put(effect_sets_.emplace_back(), none, hash_of(none))) {
            effect_sets_.clear();
            return false;
        }
    }
    effect_sets_[0].last_used = copy_tick_;

    // 中身が同じ組を探す。無ければ fresh に足す
    std::unordered_multimap<std::uint64_t, std::uint32_t> known;
    for (std::size_t i = 0; i < effect_sets_.size(); ++i) known.emplace(effect_sets_[i].hash, static_cast<std::uint32_t>(i));
    struct Fresh {
        GpuEffectSet value;
        std::uint64_t hash = 0;
        std::vector<std::size_t> items;
    };
    std::vector<Fresh> fresh;
    std::vector<bool> used(effect_sets_.size(), false);
    for (std::size_t i = 0; i < items.size(); ++i) {
        plans[i].effects = 0;
        if (!items[i].effects) continue;
        const GpuEffectSet value = to_gpu_set(*items[i].effects);
        const std::uint64_t hash = hash_of(value);
        const auto same = [&](const void* bytes) { return std::memcmp(bytes, &value, sizeof(value)) == 0; };
        const auto [first, last] = known.equal_range(hash);
        const auto it = std::find_if(first, last, [&](const auto& k) { return same(effect_sets_[k.second].bytes.data()); });
        if (it != last) {
            plans[i].effects = it->second;
            used[it->second] = true;
            effect_sets_[it->second].last_used = copy_tick_;
            continue;
        }
        const auto f = std::find_if(fresh.begin(), fresh.end(), [&](const Fresh& x) { return x.hash == hash && same(&x.value); });
        (f != fresh.end() ? *f : fresh.emplace_back(Fresh{value, hash, {}})).items.push_back(i);
    }
    // 新しい中身は、今回使わない組に上書きする (無ければ足す)。組の数は、1 フレームに使う種類の数より増えない
    std::size_t slot = 1;
    for (const Fresh& f : fresh) {
        while (slot < used.size() && used[slot]) ++slot;
        if (slot >= effect_sets_.size()) {
            effect_sets_.emplace_back();
            used.push_back(false);
        }
        used[slot] = true;
        effect_sets_[slot].last_used = copy_tick_;
        if (!put(effect_sets_[slot], f.value, f.hash)) {
            effect_sets_.clear();  // 中途半端な組を残さない (次に作り直す)
            return false;
        }
        for (const std::size_t i : f.items) plans[i].effects = static_cast<std::uint32_t>(slot);
    }
    used[0] = false;
    report.text_effects = static_cast<int>(std::count(used.begin(), used.end(), true));
    report.text_effect_uploads += static_cast<int>(fresh.size());
    while (effect_sets_.size() > 1 && effect_sets_.back().last_used + kEffectsKeepRenders < copy_tick_) effect_sets_.pop_back();
    return true;
}

// 光線の先で引く表。中身が前と同じなら送り直さない
bool Renderer::ensure_effect_table(ID3D11DeviceContext* ctx, std::wstring& error) {
    const std::size_t count = effect_sets_.size();
    if (effect_table_[0].srv && effect_table_version_ == effects_version_) return true;
    constexpr std::array<UINT, kEffectsSrvs> kStrides = {sizeof(GpuTextEffects), sizeof(GpuLetterEffects)};
    constexpr std::array<std::size_t, kEffectsSrvs> kOffsets = {offsetof(GpuEffectSet, text), offsetof(GpuEffectSet, letters)};
    if (effect_table_room_ < count) {
        const std::size_t room = std::max<std::size_t>(count + count / 2, 4);
        HRESULT hr = S_OK;
        for (std::size_t k = 0; k < kEffectsSrvs && SUCCEEDED(hr); ++k) {
            effect_table_[k] = {};
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = kStrides[k] * static_cast<UINT>(room);
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = kStrides[k];
            hr = device_->CreateBuffer(&d, nullptr, &effect_table_[k].buffer);
            if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(effect_table_[k].buffer.Get(), nullptr, &effect_table_[k].srv);
        }
        effect_table_room_ = SUCCEEDED(hr) ? room : 0;
        if (FAILED(hr)) {
            effect_table_ = {};
            error = hr_text(L"文字の効果の表の作成に失敗", hr);
            return false;
        }
    }
    std::vector<std::byte> rows;
    for (std::size_t k = 0; k < kEffectsSrvs; ++k) {
        rows.clear();
        for (const EffectSet& set : effect_sets_) {
            const auto from = set.bytes.begin() + static_cast<std::ptrdiff_t>(kOffsets[k]);
            rows.insert(rows.end(), from, from + static_cast<std::ptrdiff_t>(kStrides[k]));
        }
        const D3D11_BOX box{0, 0, 0, static_cast<UINT>(rows.size()), 1, 1};
        ctx->UpdateSubresource(effect_table_[k].buffer.Get(), 0, &box, rows.data(), 0, 0);
    }
    effect_table_version_ = effects_version_;
    return true;
}

void Renderer::bind_effects(ID3D11DeviceContext* ctx, const ItemPlan& plan) const {
    ID3D11Buffer* cb = effect_sets_[plan.effects].cb.Get();
    ctx->PSSetConstantBuffers(kEffectsCb, 1, &cb);
}

void Renderer::bind_effect_table(ID3D11DeviceContext* ctx, bool on) const {
    ID3D11ShaderResourceView* srvs[kEffectsSrvs] = {on ? effect_table_[0].srv.Get() : nullptr, on ? effect_table_[1].srv.Get() : nullptr};
    ctx->CSSetShaderResources(kEffectsSrvFirst, kEffectsSrvs, srvs);
}

// 光の通り方に効く部分 (シャインと模様のほか)。集光模様を描き直すかを比べるのに使う
std::span<const std::byte> Renderer::lasting_effects(const ItemPlan& plan) const {
    return std::span(effect_sets_[plan.effects].bytes).subspan(offsetof(GpuTextEffects, grad_stops));
}

}  // namespace text3d::win
