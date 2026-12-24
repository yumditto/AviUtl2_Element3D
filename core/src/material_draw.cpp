#include "text3d/material_draw.hpp"

#include <algorithm>

#include "text3d/extrude.hpp"
#include "text3d/refraction.hpp"

namespace text3d {

SegmentState draw_state(const PbrMaterial& m, bool crystal) {
    SegmentState s;
    s.cull = !m.double_sided;
    const float a = material_alpha(m);
    if (a <= 0.0f) {
        s.pass = DrawPass::Hidden;
    } else if (m.alpha_mode == AlphaMode::Blend && (a < 1.0f || m.alpha_image)) {
        s.pass = DrawPass::Blend;
    }
    s.textures = m.textures;
    s.refract = crystal ? light_passes(m) : refracts_scene(m);
    s.clip = m.textures != 0 && m.alpha_image && m.alpha_mode != AlphaMode::Opaque;
    return s;
}

SlotStates slot_states(const MeshMaterials& m, bool crystal) {
    SlotStates out{};
    for (int layer = 0; layer <= kMaxBorderLayers; ++layer) {
        const FaceMaterials& fm = layer == 0 ? m.text : m.borders[static_cast<std::size_t>(layer - 1)];
        const std::size_t at = static_cast<std::size_t>(layer) * 4;
        out[at + 0] = draw_state(fm.front, crystal);
        out[at + 1] = draw_state(fm.bevel, crystal);
        out[at + 2] = draw_state(fm.side, crystal);
        out[at + 3] = draw_state(fm.back, crystal);
    }
    return out;
}

bool slot_states_uniform(const SlotStates& states, std::uint64_t present) {
    const SegmentState* first = nullptr;
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (((present >> i) & 1u) == 0) continue;
        if (!first) {
            first = &states[i];
        } else if (!(states[i] == *first)) {
            return false;
        }
    }
    return true;
}

bool slot_states_uniform(const SlotStates& states) {
    return std::all_of(states.begin(), states.end(), [&](const SegmentState& s) { return s == states.front(); });
}

bool letters_need_slots(const SlotStates& states) {
    return std::any_of(states.begin(), states.end(), [&](const SegmentState& s) {
        return s.textures != 0 || s.pass == DrawPass::Hidden || s.cull != states.front().cull;
    });
}

bool same_letter_group(const SegmentState& a, const SegmentState& b) {
    return a.textures == b.textures && a.clip == b.clip && a.cull == b.cull &&
           (a.pass == DrawPass::Hidden) == (b.pass == DrawPass::Hidden);
}

std::vector<MaterialRange> material_ranges(const TextMesh& mesh, bool indexed) {
    std::vector<MaterialRange> out;
    const auto any_material = [](const ExtrudedGlyph& g) { return g.material != kNoGlyphMaterial; };
    if (std::none_of(mesh.glyphs.begin(), mesh.glyphs.end(), any_material) &&
        std::none_of(mesh.borders.begin(), mesh.borders.end(), any_material)) {
        return out;
    }
    std::uint64_t at = 0;
    const auto add = [&](const ExtrudedGlyph& g) {
        const std::size_t n = indexed ? (g.indices.empty() ? g.walls.size() : g.indices.size() / 3 * 3) + g.caps.size()
                                      : triangle_count(g) * 3;
        if (n == 0) return;
        if (!out.empty() && out.back().material == g.material && out.back().double_sided == g.double_sided &&
            out.back().first + out.back().count == at) {
            out.back().count += static_cast<std::uint32_t>(n);
        } else {
            out.push_back({static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(n), g.material, g.double_sided});
        }
        at += n;
    };
    for (const ExtrudedGlyph& g : mesh.glyphs) add(g);
    for (const ExtrudedGlyph& g : mesh.borders) add(g);
    if (at > 0xffffffffu) out.clear();  // 32 ビットの位置に収まらない (実際には無い)
    return out;
}

SlotSort sort_triangles_by_slot(std::span<const std::uint8_t> tri_slots) {
    SlotSort out;
    constexpr std::uint8_t kLast = kMeshMaterialSlots - 1;
    std::array<std::uint32_t, kMeshMaterialSlots> counts{};
    for (const std::uint8_t s : tri_slots) ++counts[std::min(s, kLast)];
    std::uint32_t sum = 0;
    for (std::size_t s = 0; s < counts.size(); ++s) {
        out.start[s] = sum;
        sum += counts[s];
        if (counts[s] > 0) out.present |= std::uint64_t{1} << s;
    }
    out.start[kMeshMaterialSlots] = sum;
    out.order.resize(tri_slots.size());
    std::array<std::uint32_t, kMeshMaterialSlots> next{};
    std::copy(out.start.begin(), out.start.begin() + kMeshMaterialSlots, next.begin());
    for (std::size_t t = 0; t < tri_slots.size(); ++t) out.order[next[std::min(tri_slots[t], kLast)]++] = static_cast<std::uint32_t>(t);
    return out;
}

std::vector<DrawSegment> plan_slot_segments(const SlotStates& states, std::uint32_t count, const SlotSort* sort) {
    std::vector<DrawSegment> out;
    if (count == 0) return out;
    if (!sort || slot_states_uniform(states, sort->present)) {
        // 使っている枠の描き方が同じ: 並びを変えずに全体を 1 回で (sort が無ければ 36 枠が同じと分かっているとき)
        SegmentState st = states.front();
        if (sort) {
            for (std::size_t s = 0; s < states.size(); ++s) {
                if ((sort->present >> s) & 1u) {
                    st = states[s];
                    break;
                }
            }
        }
        out.push_back({0, count, kSlotMaterial, st, false});
        return out;
    }
    for (std::size_t s = 0; s < states.size(); ++s) {
        const std::uint32_t a = sort->start[s], b = sort->start[s + 1];
        if (b <= a) continue;
        out.push_back({a * 3, (b - a) * 3, kSlotMaterial, states[s], true});
    }
    return out;
}

std::vector<DrawSegment> plan_range_segments(std::span<const MaterialRange> ranges, std::span<const PbrMaterial> materials,
                                             std::uint32_t slot_materials, std::uint32_t limit, SegmentState fallback, bool crystal) {
    std::vector<DrawSegment> out;
    for (const MaterialRange& r : ranges) {
        if (r.first >= limit || r.count == 0) continue;
        const std::uint32_t count = std::min(r.count, limit - r.first);
        DrawSegment seg{r.first, count, kSlotMaterial, fallback, false};
        if (r.material < materials.size()) {
            seg.state = draw_state(materials[r.material], crystal);
            if (r.material >= slot_materials) seg.material = r.material;
        }
        if (r.double_sided && seg.state.cull) {
            seg.state.cull = false;
            seg.state.front_first = true;
        }
        out.push_back(seg);
    }
    return out;
}

std::vector<DrawSegment> order_segments(std::vector<DrawSegment> segments, bool blend) {
    std::vector<DrawSegment> out;
    out.reserve(segments.size());
    const auto rank = [](const SegmentState& s) {
        if (s.pass == DrawPass::Hidden) return -1;
        return s.pass == DrawPass::Blend ? 2 : s.refract ? 1 : 0;
    };
    for (int order = 0; order < 3; ++order) {
        for (const DrawSegment& s : segments) {
            if (rank(s.state) != order || s.count == 0) continue;
            if (!out.empty()) {
                DrawSegment& last = out.back();
                const bool own_order = s.state.front_first && (blend || s.state.pass == DrawPass::Blend);
                if (!own_order && last.state == s.state && last.sorted == s.sorted && last.material == s.material &&
                    last.first + last.count == s.first) {
                    last.count += s.count;
                    continue;
                }
            }
            out.push_back(s);
        }
    }
    return out;
}

}  // namespace text3d
