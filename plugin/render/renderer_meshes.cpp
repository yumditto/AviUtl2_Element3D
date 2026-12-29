// 描画 (Renderer) の形と頂点: 頂点の詰め直し、頂点・番号・写し (散布) のバッファ、描く命令 (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>

#include "text3d/parallel.hpp"
#include "text3d/text_mesh.hpp"

namespace text3d::win {

namespace {

std::uint32_t pack_face(FaceId f) {
    return static_cast<std::uint32_t>(f.group) | (static_cast<std::uint32_t>(f.segment) << 8) |
           (static_cast<std::uint32_t>(f.layer) << 16);
}

GpuVertex to_gpu(const MeshVertex& v) {
    return {v.pos.x,     v.pos.y,     v.pos.z,      v.normal.x,   v.normal.y,   v.normal.z,
            pack_face(v.face), v.rest.x, v.rest.y, v.rest.z,
            {v.glyph_lo_x, v.glyph_lo_y, v.glyph_hi_x, v.glyph_hi_y}, v.letter, v.uv.x, v.uv.y};
}

}  // namespace

GpuVertices to_gpu_vertices(const TriangleList& tris) {
    GpuVertices out;
    out.reserve(tris.size());
    for (const MeshVertex& v : tris) out.push_back(to_gpu(v));
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh) {
    // 頂点を共有する形 (読み込んだモデル) は、3 頂点ずつに広げてから直す (番号で描かないとき用)
    const auto indexed = [](const ExtrudedGlyph& g) { return !g.indices.empty(); };
    if (std::any_of(mesh.glyphs.begin(), mesh.glyphs.end(), indexed) ||
        std::any_of(mesh.borders.begin(), mesh.borders.end(), indexed)) {
        return to_gpu_vertices(concat_triangles(mesh));
    }
    // 仕事 = 三角形の並びの一部 (src から count 個を out[dst] へ)。並びは concat_triangles と同じ
    struct Piece {
        const MeshVertex* src;
        std::size_t count;
        std::size_t dst;
    };
    constexpr std::size_t kPiece = std::size_t{1} << 16;
    std::vector<Piece> pieces;
    std::size_t total = 0;
    const auto add = [&](const TriangleList& list) {
        for (std::size_t i = 0; i < list.size(); i += kPiece) {
            const std::size_t n = std::min(kPiece, list.size() - i);
            pieces.push_back({list.data() + i, n, total});
            total += n;
        }
    };
    for (const auto& g : mesh.glyphs) {
        add(g.walls);
        add(g.caps);
    }
    for (const auto& g : mesh.borders) {
        add(g.walls);
        add(g.caps);
    }
    GpuVertices out(total);
    const auto fill = [&](std::size_t i) {
        const Piece& p = pieces[i];
        for (std::size_t k = 0; k < p.count; ++k) out[p.dst + k] = to_gpu(p.src[k]);
    };
    if (pieces.size() > 1) {
        text3d::parallel_for(pieces.size(), fill);
    } else if (!pieces.empty()) {
        fill(0);
    }
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices) {
    indices.clear();
    const auto indexed = [](const ExtrudedGlyph& g) { return !g.indices.empty(); };
    if (std::none_of(mesh.glyphs.begin(), mesh.glyphs.end(), indexed) &&
        std::none_of(mesh.borders.begin(), mesh.borders.end(), indexed)) {
        return to_gpu_vertices(mesh);  // 頂点を共有する形が無い: 今まで通り 3 頂点ずつ
    }
    // 形ごと (文字 → 縁取り) に、頂点 (walls → caps) の置き場所と番号の置き場所を決める
    struct Part {
        const ExtrudedGlyph* g;
        std::size_t vertex_at;  // walls の先頭の頂点の番号 (caps はその後ろ)
        std::size_t index_at;
    };
    std::vector<Part> parts;
    std::size_t vertices = 0, index_total = 0;
    const auto add = [&](const ExtrudedGlyph& g) {
        parts.push_back({&g, vertices, index_total});
        vertices += g.walls.size() + g.caps.size();
        index_total += (g.indices.empty() ? g.walls.size() : g.indices.size() / 3 * 3) + g.caps.size();
    };
    for (const auto& g : mesh.glyphs) add(g);
    for (const auto& g : mesh.borders) add(g);
    if (vertices > std::numeric_limits<std::uint32_t>::max()) {
        return to_gpu_vertices(mesh);  // 32 ビットの番号に収まらない (実際には無い)
    }
    GpuVertices out(vertices);
    indices.resize(index_total);
    const auto fill = [&](std::size_t i) {
        const Part& p = parts[i];
        const ExtrudedGlyph& g = *p.g;
        GpuVertex* dst = out.data() + p.vertex_at;
        for (const MeshVertex& v : g.walls) *dst++ = to_gpu(v);
        for (const MeshVertex& v : g.caps) *dst++ = to_gpu(v);
        std::uint32_t* ind = indices.data() + p.index_at;
        const auto base = static_cast<std::uint32_t>(p.vertex_at);
        if (g.indices.empty()) {
            for (std::size_t k = 0; k < g.walls.size(); ++k) *ind++ = base + static_cast<std::uint32_t>(k);
        } else {
            const std::size_t n = g.indices.size() / 3 * 3;
            const auto walls = static_cast<std::uint32_t>(g.walls.size());
            for (std::size_t k = 0; k < n; ++k) *ind++ = base + std::min(g.indices[k], walls == 0 ? 0u : walls - 1u);
        }
        const auto caps_base = base + static_cast<std::uint32_t>(g.walls.size());
        for (std::size_t k = 0; k < g.caps.size(); ++k) *ind++ = caps_base + static_cast<std::uint32_t>(k);
    };
    if (parts.size() > 1) {
        text3d::parallel_for(parts.size(), fill);
    } else if (!parts.empty()) {
        fill(0);
    }
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices, std::vector<MaterialRange>& ranges) {
    GpuVertices out = to_gpu_vertices(mesh, indices);
    ranges = material_ranges(mesh, !indices.empty());
    // 位置の数え方が直した結果と合わなければ使わない (頂点の面の枠で描く)
    const std::uint64_t total = indices.empty() ? out.size() : indices.size();
    std::uint64_t sum = 0;
    for (const MaterialRange& r : ranges) sum = std::max<std::uint64_t>(sum, std::uint64_t{r.first} + r.count);
    if (sum != total) ranges.clear();
    return out;
}

void share_vertices(GpuVertices& vertices, std::vector<std::uint32_t>& indices) {
    static_assert(sizeof(GpuVertex) == 17 * sizeof(std::uint32_t), "すき間 (詰め物) があると、値の比較が正しくない");
    if (!indices.empty() || vertices.empty() || vertices.size() > 0x7fffffffu) return;
    std::size_t slots = 16;
    while (slots < vertices.size() * 2) slots *= 2;
    constexpr std::uint32_t kEmpty = 0xffffffffu;
    std::vector<std::uint32_t> table(slots, kEmpty);
    indices.resize(vertices.size());
    std::uint32_t count = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        std::uint32_t words[17];
        std::memcpy(words, &vertices[i], sizeof(words));
        std::uint64_t h = 0;
        for (const std::uint32_t w : words) h = (h ^ w) * 0x9e3779b97f4a7c15ull;
        std::size_t at = static_cast<std::size_t>(h >> 20) & (slots - 1);
        while (table[at] != kEmpty && std::memcmp(&vertices[table[at]], &vertices[i], sizeof(GpuVertex)) != 0) {
            at = (at + 1) & (slots - 1);
        }
        if (table[at] == kEmpty) {
            table[at] = count;
            if (count != i) vertices[count] = vertices[i];  // 前から詰める (count は i を超えない)
            ++count;
        }
        indices[i] = table[at];
    }
    vertices.resize(count);
    vertices.shrink_to_fit();
}

GpuVertices to_gpu_vertices(const AnimatedTextMesh& mesh, std::vector<TranslucentRange>& ranges) {
    GpuVertices out = to_gpu_vertices(mesh.triangles);
    ranges.clear();
    ranges.reserve(mesh.translucent.size());
    for (const TranslucentGlyph& g : mesh.translucent) {
        if (g.first + g.count > out.size() || g.count == 0) continue;
        // 透明度 (0 = 不透明, 255 = 透明)。半透明の範囲に入れた文字は 1 以上にする
        const float a = std::clamp(g.opacity, 0.0f, 1.0f);
        const auto t = static_cast<std::uint32_t>(std::clamp(std::lround((1.0f - a) * 255.0f), 1L, 255L));
        for (std::size_t k = g.first; k < g.first + g.count; ++k) out[k].face = (out[k].face & 0x00ffffffu) | (t << 24);
        TranslucentRange r{static_cast<std::uint32_t>(g.first), static_cast<std::uint32_t>(g.count), g.center, {}};
        const GpuVertex& v0 = out[g.first];
        r.bounds = {{v0.px, v0.py, v0.pz}, {v0.px, v0.py, v0.pz}};
        for (std::size_t k = g.first; k < g.first + g.count; ++k) {
            const GpuVertex& v = out[k];
            r.bounds.min = {std::min(r.bounds.min.x, v.px), std::min(r.bounds.min.y, v.py), std::min(r.bounds.min.z, v.pz)};
            r.bounds.max = {std::max(r.bounds.max.x, v.px), std::max(r.bounds.max.y, v.py), std::max(r.bounds.max.z, v.pz)};
        }
        ranges.push_back(r);
    }
    return out;
}

GpuVertices quads_to_gpu_vertices(const QuadList& quads) {
    GpuVertices out;
    out.reserve(quads.size() / 4 * 6);
    for (size_t i = 0; i + 3 < quads.size(); i += 4) {
        for (size_t k : {0u, 1u, 2u, 0u, 2u, 3u}) out.push_back(to_gpu(quads[i + k]));
    }
    return out;
}

Renderer::MeshBuffer* Renderer::vertex_buffer(const DrawItem& item, RenderReport& report) {
    MeshBuffer& mb = meshes_[item.cache_key];
    if (mb.vb && mb.version == item.version) return &mb;
    mb.vb.Reset();
    mb.ib.Reset();
    mb.count = 0;
    mb.index_count = 0;
    mb.slot_ready = false;
    mb.slot_limit = 0;
    mb.slot_ib.Reset();
    mb.slot_present = 0;
    mb.letters_ready = false;
    mb.letters_ib.Reset();
    mb.letters_start.clear();
    mb.version = item.version;
    mb.serial = ++mesh_serial_;
    if (item.vertices->empty()) return nullptr;

    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.ByteWidth = static_cast<UINT>(item.vertices->size() * sizeof(GpuVertex));
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = item.vertices->data();
    HRESULT hr = device_->CreateBuffer(&bd, &init, &mb.vb);
    if (FAILED(hr)) {
        report.error = hr_text(L"頂点バッファの作成に失敗", hr);
        mb.vb.Reset();
        return nullptr;
    }
    if (item.indices && !item.indices->empty()) {
        D3D11_BUFFER_DESC ibd{};
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        ibd.ByteWidth = static_cast<UINT>(item.indices->size() * sizeof(std::uint32_t));
        D3D11_SUBRESOURCE_DATA iinit{};
        iinit.pSysMem = item.indices->data();
        hr = device_->CreateBuffer(&ibd, &iinit, &mb.ib);
        if (FAILED(hr)) {
            report.error = hr_text(L"番号のバッファの作成に失敗", hr);
            mb.vb.Reset();
            mb.ib.Reset();
            return nullptr;
        }
        mb.index_count = static_cast<UINT>(item.indices->size());
    }
    mb.count = static_cast<UINT>(item.vertices->size());
    return &mb;
}

// 頂点の面の種類 (pack_face) → 面の枠
static std::uint8_t slot_of_face(std::uint32_t face) {
    FaceId f;
    f.group = static_cast<FaceGroup>(face & 0xffu);
    f.layer = static_cast<std::uint8_t>((face >> 16) & 0xffu);
    return static_cast<std::uint8_t>(mesh_material_slot(f));
}

static HRESULT create_index_buffer(ID3D11Device* device, const std::vector<std::uint32_t>& ib, ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    bd.ByteWidth = static_cast<UINT>(ib.size() * sizeof(std::uint32_t));
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = ib.data();
    return device->CreateBuffer(&bd, &init, &out);
}

bool Renderer::ensure_slot_order(const DrawItem& item, MeshBuffer& mb, UINT limit) {
    if (mb.slot_ready && mb.slot_limit == limit) return mb.slot_ib != nullptr;
    mb.slot_ready = true;
    mb.slot_limit = limit;
    mb.slot_ib.Reset();
    mb.slot_present = 0;
    // 三角形ごとの枠 (1 つめの頂点の面の種類。三角形の中は同じ)
    const bool indexed = item.indices && !item.indices->empty() && mb.ib;
    const std::size_t tris = limit / 3;
    const auto vertex_of = [&](std::size_t element) -> std::uint32_t {
        return indexed ? (*item.indices)[element] : static_cast<std::uint32_t>(element);
    };
    std::vector<std::uint8_t> slots(tris);
    for (std::size_t t = 0; t < tris; ++t) {
        const std::uint32_t v = vertex_of(t * 3);
        if (v >= item.vertices->size()) continue;
        slots[t] = slot_of_face((*item.vertices)[v].face);
    }
    const SlotSort sort = sort_triangles_by_slot(slots);
    std::vector<std::uint32_t> ib(tris * 3);
    for (std::size_t k = 0; k < tris; ++k) {
        const std::size_t t = sort.order[k];
        for (std::size_t c = 0; c < 3; ++c) ib[k * 3 + c] = vertex_of(t * 3 + c);
    }
    if (ib.empty()) return false;
    if (FAILED(create_index_buffer(device_.Get(), ib, mb.slot_ib))) {
        mb.slot_ib.Reset();
        return false;
    }
    mb.slot_start = sort.start;
    mb.slot_present = sort.present;
    return true;
}

bool Renderer::ensure_letters_order(const DrawItem& item, MeshBuffer& mb) {
    if (mb.letters_ready) return mb.letters_ib != nullptr;
    mb.letters_ready = true;
    std::vector<std::uint32_t> ib;
    std::vector<std::uint8_t> slots;
    for (const TranslucentRange& r : *item.translucent) {
        auto& start = mb.letters_start.emplace_back();
        const auto base = static_cast<std::uint32_t>(ib.size());
        start.fill(base);
        if (std::size_t{r.first} + r.count > item.vertices->size()) continue;
        const std::size_t tris = r.count / 3;
        slots.resize(tris);
        for (std::size_t t = 0; t < tris; ++t) slots[t] = slot_of_face((*item.vertices)[r.first + t * 3].face);
        const SlotSort sort = sort_triangles_by_slot(slots);
        for (const std::uint32_t t : sort.order) {
            for (std::uint32_t c = 0; c < 3; ++c) ib.push_back(r.first + t * 3 + c);
        }
        for (std::size_t s = 0; s < start.size(); ++s) start[s] = base + sort.start[s] * 3;
    }
    return !ib.empty() && SUCCEEDED(create_index_buffer(device_.Get(), ib, mb.letters_ib));
}

void Renderer::for_letter_groups(const MeshBuffer& mb, const ItemPlan& plan, std::size_t letter,
                                 const std::function<void(UINT, UINT, const SegmentState&)>& fn) {
    const auto& start = mb.letters_start[letter];
    const SegmentState* group = nullptr;  // まとめている枠の描き方
    std::uint32_t first = 0;
    for (std::size_t i = 0; i < plan.states.size(); ++i) {
        if (start[i] == start[i + 1]) continue;  // 使っていない枠
        const SegmentState& st = plan.states[i];
        if (group && same_letter_group(*group, st)) continue;
        if (group && group->pass != DrawPass::Hidden) fn(first, start[i] - first, *group);
        group = &st;
        first = start[i];
    }
    if (group && group->pass != DrawPass::Hidden) fn(first, start.back() - first, *group);
}

HRESULT Renderer::create_copy_buffer(std::size_t count, const CopyMatrix* data, CopyBuffer& out) const {
    out = CopyBuffer{};
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(count * sizeof(CopyMatrix));
    bd.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
    if (!data) bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(CopyMatrix);
    const D3D11_SUBRESOURCE_DATA init{data, 0, 0};
    HRESULT hr = device_->CreateBuffer(&bd, data ? &init : nullptr, &out.buffer);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(out.buffer.Get(), nullptr, &out.srv);
    if (FAILED(hr)) out = CopyBuffer{};
    else out.count = count;
    return hr;
}

std::uint32_t Renderer::bind_copies(ID3D11DeviceContext* ctx, const DrawItem& item, const Mat4& clip, CopyOrder order, const Vec2& margin,
                                    bool keep) {
    copies_ = 1;
    if (!item.copies) return 0;
    const std::vector<CopyMatrix>& list = item.copies->items;
    ID3D11ShaderResourceView* srv = nullptr;
    const auto bind = [&](std::uint32_t count) {
        copies_ = srv ? count : 0;  // メモリ不足などで作れなければ、この物は描かない
        ctx->VSSetShaderResources(kCopiesSrv, 1, &srv);
        ctx->PSSetShaderResources(kCopiesSrv, 1, &srv);
        return copies_;
    };
    std::array<float, 25> view{};
    if (keep) {
        std::memcpy(view.data(), &clip.m[0][0], sizeof(float) * 16);
        const Bounds& b = item.copy_box;
        const float rest[9] = {b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, margin.x, margin.y, static_cast<float>(order)};
        std::copy(std::begin(rest), std::end(rest), view.begin() + 16);
        for (PickedCopies& p : picked_copies_) {
            if (p.serial != item.copies->serial || p.view != view) continue;
            if (p.buffer.last_used != copy_tick_) copies_in_view_ += p.count;
            p.buffer.last_used = copy_tick_;
            srv = p.buffer.srv.Get();
            return bind(p.count);
        }
    }
    const std::vector<std::uint32_t> draws = copies_to_draw(*item.copies, item.copy_box, clip, order, margin);
    if (keep) copies_in_view_ += draws.size();
    const auto count = static_cast<std::uint32_t>(draws.size());
    const auto write = [&](CopyBuffer& b) {
        if (draws.empty()) return true;
        if (b.count < draws.size() && FAILED(create_copy_buffer(draws.size() + draws.size() / 4, nullptr, b))) return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(b.buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        auto* out = static_cast<CopyMatrix*>(mapped.pData);
        for (const std::uint32_t i : draws) *out++ = list[i];
        ctx->Unmap(b.buffer.Get(), 0);
        return true;
    };
    if ((order == CopyOrder::All || order == CopyOrder::Listed) && draws.size() == list.size()) {
        CopyBuffer& b = copy_buffers_[item.copies->serial];
        if (!b.buffer) create_copy_buffer(list.size(), list.data(), b);
        b.last_used = copy_tick_;
        srv = b.srv.Get();
    } else if (keep) {
        // 視点が動いている間は毎回選び直すので、前の前より古いものを書き直して使う
        auto old = std::find_if(picked_copies_.begin(), picked_copies_.end(),
                                [&](const PickedCopies& p) { return p.buffer.last_used + 1 < copy_tick_ && p.buffer.count >= draws.size(); });
        if (old == picked_copies_.end()) old = picked_copies_.insert(old, PickedCopies{});
        if (write(old->buffer)) {
            old->serial = item.copies->serial;
            old->view = view;
            old->count = count;
            old->buffer.last_used = copy_tick_;
            srv = old->buffer.srv.Get();
        } else {
            picked_copies_.erase(old);
        }
    } else if (!draws.empty() && write(copy_scratch_)) {
        srv = copy_scratch_.srv.Get();
    }
    return bind(count);
}

// 物を描く。写し (散布) と、被写界深度の高品質の奥行きの区切りの数だけ重ねて描く
void Renderer::draw(ID3D11DeviceContext* ctx, UINT count, UINT first, bool indexed) const {
    const UINT instances = instances_ * copies_;
    if (instances == 0) return;
    if (instances > 1) {
        if (indexed) ctx->DrawIndexedInstanced(count, instances, first, 0, 0);
        else ctx->DrawInstanced(count, instances, first, 0);
    } else if (indexed) {
        ctx->DrawIndexed(count, first, 0);
    } else {
        ctx->Draw(count, first);
    }
}

void Renderer::draw_segment(ID3D11DeviceContext* ctx, const MeshBuffer& mb, const DrawSegment& seg) {
    if (seg.sorted) {
        ctx->IASetIndexBuffer(mb.slot_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        draw(ctx, seg.count, seg.first, true);
        ctx->IASetIndexBuffer(mb.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    } else {
        draw(ctx, seg.count, seg.first, mb.ib != nullptr);
    }
}

void Renderer::bind_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb) {
    ID3D11Buffer* vb = mb.vb.Get();
    const UINT stride = sizeof(GpuVertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    if (mb.ib) ctx->IASetIndexBuffer(mb.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
}

UINT Renderer::draw_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb, UINT count_limit) {
    bind_mesh(ctx, mb);
    if (mb.ib) {
        const UINT n = std::min(count_limit, mb.index_count);
        if (n > 0) draw(ctx, n, 0, true);
        return n;
    }
    const UINT n = std::min(count_limit, mb.count);
    if (n > 0) draw(ctx, n, 0, false);
    return n;
}

}  // namespace text3d::win
