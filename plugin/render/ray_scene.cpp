#include "ray_scene.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>

#include "d3d_renderer.hpp"
#include "text3d/copies.hpp"
#include "text3d/material_draw.hpp"
#include "text3d/parallel.hpp"

namespace text3d::win {

using Microsoft::WRL::ComPtr;

namespace {

constexpr std::uint64_t kKeepUpdates = 60;  // 使わなくなった形を捨てるまでの回数 (何個ものオブジェクトを交互に描くことがある)

template <class T>
void append(std::string& key, const T& v) {
    static_assert(std::is_trivially_copyable_v<T>);
    key.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

// 見えない (切り抜き・不透明度 0) 面の枠のビット
std::uint64_t hidden_slots(const MeshMaterials& materials) {
    const SlotStates states = slot_states(materials);
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (states[i].pass == DrawPass::Hidden) bits |= std::uint64_t{1} << i;
    }
    return bits;
}

// 範囲 (モデル) の質感の番号。範囲の外か、面の枠で決める範囲なら null
const PbrMaterial* range_material(const DrawItem& item, const MaterialRange& range) {
    return item.range_materials && range.material < item.range_materials->size() ? &(*item.range_materials)[range.material] : nullptr;
}

// 同じなら同じ木になるもの: 形・見えない面・変形
std::string shape_key(const RayScene::Object& object) {
    const DrawItem& item = *object.item;
    std::string key;
    append(key, item.cache_key);
    append(key, item.version);
    append(key, hidden_slots(*object.materials));
    if (item.ranges) {
        for (const MaterialRange& r : *item.ranges) {
            const PbrMaterial* m = range_material(item, r);
            key.push_back(!m ? 's' : draw_state(*m).pass == DrawPass::Hidden ? 'h' : 'r');
        }
    }
    if (item.deform_count > 0) {
        append(key, item.deform_eps);
        for (int i = 0; i < std::min(item.deform_count, kMaxMeshDeforms); ++i) {
            const MeshDeform& d = item.deforms[static_cast<std::size_t>(i)];
            for (const float v : {static_cast<float>(d.type), d.axis.x, d.axis.y, d.axis.z, d.u.x, d.u.y, d.u.z, d.v.x, d.v.y, d.v.z, d.center.x,
                                  d.center.y, d.center.z, d.lo, d.hi, d.base, d.length, d.amount, d.freq, d.phase}) {
                append(key, v);
            }
        }
        if (item.deform_in_group) {
            append(key, item.deform_to);
            append(key, item.deform_from);
        }
    }
    return key;
}

RayMesh build_shape(const RayScene::Object& object) {
    const DrawItem& item = *object.item;
    const GpuVertices& vertices = *item.vertices;
    const std::vector<std::uint32_t>* indices = item.indices && !item.indices->empty() ? item.indices : nullptr;
    const std::size_t count = (indices ? indices->size() : vertices.size()) / 3;
    constexpr std::uint32_t kHidden = 0xffffffffu;

    // 三角形ごとの、範囲の質感の番号 + 1 (0 なら面の枠)
    std::vector<std::uint32_t> range;
    if (item.ranges && !item.ranges->empty()) {
        range.assign(count, 0);
        for (const MaterialRange& r : *item.ranges) {
            const PbrMaterial* m = range_material(item, r);
            const std::uint32_t value = !m ? 0u : draw_state(*m).pass == DrawPass::Hidden ? kHidden : r.material + 1;
            const std::size_t first = std::min<std::size_t>(r.first / 3, count), last = std::min<std::size_t>((std::size_t{r.first} + r.count) / 3, count);
            std::fill(range.begin() + static_cast<std::ptrdiff_t>(first), range.begin() + static_cast<std::ptrdiff_t>(last), value);
        }
    }
    // 頂点シェーダで掛ける変形を、ここでは先に掛けておく
    struct Moved {
        Vec3 position, normal;
    };
    std::vector<Moved> moved;
    if (item.deform_count > 0 && item.deform_vertex) {
        moved.resize(vertices.size());
        constexpr std::size_t kPart = 1024;
        parallel_for((vertices.size() + kPart - 1) / kPart, [&](std::size_t part) {
            for (std::size_t i = part * kPart; i < std::min(vertices.size(), (part + 1) * kPart); ++i) {
                const GpuVertex& v = vertices[i];
                moved[i] = {{v.px, v.py, v.pz}, {v.nx, v.ny, v.nz}};
                item.deform_vertex(moved[i].position, moved[i].normal);
            }
        });
    }
    const std::uint64_t hidden = hidden_slots(*object.materials);
    return build_ray_mesh(count, [&](std::size_t t) {
        RaySource out{};  // 返すと面積 0 なので除かれる
        const std::uint32_t own = range.empty() ? 0u : range[t];
        if (own == kHidden) return out;
        std::size_t at[3];
        for (std::size_t c = 0; c < 3; ++c) {
            at[c] = indices ? (*indices)[t * 3 + c] : t * 3 + c;
            if (at[c] >= vertices.size()) return out;
        }
        const GpuVertex& a = vertices[at[0]];
        FaceId face;
        face.group = static_cast<FaceGroup>(a.face & 0xffu);
        face.layer = static_cast<std::uint8_t>((a.face >> 16) & 0xffu);
        if (own == 0u && ((hidden >> mesh_material_slot(face)) & 1u) != 0u) return out;
        for (std::size_t c = 0; c < 3; ++c) {
            const GpuVertex& v = vertices[at[c]];
            out.position[c] = moved.empty() ? Vec3{v.px, v.py, v.pz} : moved[at[c]].position;
            out.normal[c] = moved.empty() ? Vec3{v.nx, v.ny, v.nz} : moved[at[c]].normal;
            out.rest[c] = {v.rx, v.ry};
        }
        out.box_lo = {a.glyph_box[0], a.glyph_box[1]};
        out.box_hi = {a.glyph_box[2], a.glyph_box[3]};
        out.face = a.face;
        out.letter = a.letter;
        out.range = own;
        return out;
    });
}

std::wstring failed(const wchar_t* what, HRESULT hr, std::size_t bytes) {
    wchar_t buf[160];
    std::swprintf(buf, std::size(buf), L"%ls (%.0f MB, hr=0x%08lX)", what, static_cast<double>(bytes) / 1048576.0, static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

HRESULT RayScene::create(ID3D11Device* device, UINT stride, std::size_t count, bool dynamic, Buffer& out) {
    out = Buffer{};
    count = std::max<std::size_t>(count, 1);
    if (count > std::numeric_limits<UINT>::max() / stride) return E_OUTOFMEMORY;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(count) * stride;
    bd.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    if (dynamic) bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    HRESULT hr = device->CreateBuffer(&bd, nullptr, &out.buffer);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(out.buffer.Get(), nullptr, &out.srv);
    if (FAILED(hr)) {
        out = Buffer{};
        return hr;
    }
    out.count = count;
    return S_OK;
}

// 毎フレーム書き直すバッファ。足りなければ大きくする
HRESULT RayScene::write(ID3D11Device* device, ID3D11DeviceContext* ctx, UINT stride, std::size_t count, const void* data, Buffer& buffer) {
    if (buffer.count < std::max<std::size_t>(count, 1)) {
        const HRESULT hr = create(device, stride, std::max<std::size_t>(count + count / 2, 16), true, buffer);
        if (FAILED(hr)) return hr;
    }
    if (count == 0) return S_OK;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = ctx->Map(buffer.buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) return hr;
    std::memcpy(mapped.pData, data, count * stride);
    ctx->Unmap(buffer.buffer.Get(), 0);
    return S_OK;
}

namespace {
// 作ってあるバッファの first 番目から書く
template <class T>
void put(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, std::size_t first, const std::vector<T>& data) {
    if (data.empty()) return;
    const D3D11_BOX box{static_cast<UINT>(first * sizeof(T)), 0, 0, static_cast<UINT>((first + data.size()) * sizeof(T)), 1, 1};
    ctx->UpdateSubresource(buffer, 0, &box, data.data(), 0, 0);
}
}  // namespace

bool RayScene::upload_shapes(ID3D11Device* device, ID3D11DeviceContext* ctx, std::span<Shape* const> used, std::size_t top_nodes,
                             std::wstring& error) {
    std::vector<std::uint64_t> want;
    want.reserve(used.size());
    for (const Shape* s : used) want.push_back(s->serial);
    if (nodes_.buffer && want == uploaded_ && top_nodes <= top_capacity_) return true;
    uploaded_.clear();
    top_capacity_ = std::max<std::size_t>(top_nodes * 2, 64);
    std::size_t nodes = top_capacity_, triangles = 0;
    for (Shape* s : used) {
        s->node_base = static_cast<std::uint32_t>(nodes);
        s->triangle_base = static_cast<std::uint32_t>(triangles);
        nodes += s->mesh.nodes.size();
        triangles += s->mesh.triangles.size();
    }
    bytes_ = nodes * sizeof(BvhNode) + triangles * (sizeof(RayTriangle) + sizeof(RayCorners));
    // 前のものを放してから作る (GPU のメモリを 2 倍使わない)
    nodes_ = triangles_ = corners_ = Buffer{};
    HRESULT hr = create(device, sizeof(BvhNode), nodes, false, nodes_);
    if (SUCCEEDED(hr)) hr = create(device, sizeof(RayTriangle), triangles, false, triangles_);
    if (SUCCEEDED(hr)) hr = create(device, sizeof(RayCorners), triangles, false, corners_);
    if (FAILED(hr)) {
        error = failed(L"光線で調べる形を GPU に置けません", hr, bytes_);
        nodes_ = triangles_ = corners_ = Buffer{};
        return false;
    }
    for (const Shape* s : used) {
        put(ctx, nodes_.buffer.Get(), s->node_base, s->mesh.nodes);
        put(ctx, triangles_.buffer.Get(), s->triangle_base, s->mesh.triangles);
        put(ctx, corners_.buffer.Get(), s->triangle_base, s->mesh.corners);
    }
    uploaded_ = std::move(want);
    return true;
}

// 変わった形の前の木と、しばらく使っていない木を捨てる
void RayScene::evict() {
    std::vector<const void*> current;
    for (const auto& [key, s] : shapes_) {
        if (s.last_used == tick_) current.push_back(s.owner);
    }
    std::sort(current.begin(), current.end());
    std::erase_if(shapes_, [&](const auto& kv) {
        const Shape& s = kv.second;
        return s.last_used != tick_ && (s.last_used + kKeepUpdates < tick_ || std::binary_search(current.begin(), current.end(), s.owner));
    });
}

bool RayScene::update(ID3D11Device* device, ID3D11DeviceContext* ctx, std::span<const Object> objects, std::span<const std::byte> materials,
                      UINT stride, Stats& stats, std::wstring& error) {
    ++tick_;
    // 1. 形の木
    std::vector<Shape*> used;             // 今回使う形 (重なりなし)
    std::vector<const Shape*> placed;     // 物ごとの形
    std::vector<Bounds> boxes;
    std::vector<RayInstance> instances;
    std::vector<std::size_t> from;  // instances の i 番目 = objects の何番目か
    for (const Object& object : objects) {
        const DrawItem& item = *object.item;
        const auto [it, inserted] = shapes_.try_emplace(shape_key(object));
        Shape& shape = it->second;
        if (inserted) {
            const auto t0 = std::chrono::steady_clock::now();
            shape.owner = item.cache_key;
            shape.mesh = build_shape(object);
            shape.serial = ++serial_;
            stats.build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ++stats.built;
        }
        if (shape.last_used != tick_) {
            shape.last_used = tick_;
            if (!shape.mesh.empty()) {
                used.push_back(&shape);
                stats.triangles += shape.mesh.triangles.size();
            }
        }
        if (shape.mesh.empty()) continue;
        const auto place = [&](const Mat4& world) {
            RayInstance instance;
            if (!set_instance_transform(instance, world)) return;
            instance.material_base = object.material_base;
            instance.flags = (item.effects ? kRayTextEffects : 0u) | (item.shadow_slices != 0 ? kRayCastsShadow : 0u) |
                             (item.receive_shadows ? kRayReceivesShadow : 0u) | (object.effects << kRayEffectsShift);
            boxes.push_back(transform_bounds(world, shape.mesh.bounds));
            instances.push_back(instance);
            placed.push_back(&shape);
            from.push_back(static_cast<std::size_t>(&object - objects.data()));
        };
        if (!item.copies) {
            place(item.world);
            continue;
        }
        // 写し (散布 M2-49): 形の木は 1 つのまま、写しごとに物を置く
        for (const CopyMatrix& c : item.copies->items) place(item.world * to_mat4(c));
    }
    evict();
    // 2. 物の木と、つないだ形のバッファ
    const auto same = [](const Bounds& a, const Bounds& b) { return std::memcmp(&a, &b, sizeof(Bounds)) == 0; };
    if (top_.nodes.empty() || !std::equal(boxes.begin(), boxes.end(), top_boxes_.begin(), top_boxes_.end(), same)) {
        top_ = build_bvh(boxes, 1, kSceneBvhDepth);
        top_boxes_ = boxes;
    }
    const Bvh& top = top_;
    // クリスタルが自分だけを調べるための、写しだけの木。物の木の後ろに並べる
    std::vector<std::uint32_t> place_of(instances.size(), kNoInstance);  // instances の番号 → 木の葉の順 (木に入らなければ kNoInstance)
    for (std::size_t i = 0; i < top.order.size(); ++i) place_of[top.order[i]] = static_cast<std::uint32_t>(i);
    std::vector<BvhNode> own;
    instance_of_.assign(objects.size(), kNoInstance);
    root_of_.assign(objects.size(), kBvhLeaf);
    for (std::size_t first = 0; first < from.size();) {
        const std::size_t object = from[first];
        std::size_t last = first + 1;
        while (last < from.size() && from[last] == object) ++last;
        const auto any = std::find_if(place_of.begin() + static_cast<std::ptrdiff_t>(first), place_of.begin() + static_cast<std::ptrdiff_t>(last),
                                      [](std::uint32_t p) { return p != kNoInstance; });
        if (any == place_of.begin() + static_cast<std::ptrdiff_t>(last)) {
            first = last;
            continue;
        }
        instance_of_[object] = *any;
        root_of_[object] = kBvhLeaf | *any;
        if (last - first > 1 && objects[object].alone) {
            Bvh sub = build_bvh(std::span(boxes).subspan(first, last - first), 1, kSceneBvhDepth);
            const auto base = static_cast<std::uint32_t>(top.nodes.size() + own.size());
            for (BvhNode& n : sub.nodes) {
                for (std::uint32_t* link : {&n.link0, &n.link1}) {
                    *link = (*link & kBvhLeaf) != 0 ? kBvhLeaf | place_of[first + sub.order[*link & kBvhFirstMask]] : *link + base;
                }
            }
            root_of_[object] = base;
            own.insert(own.end(), sub.nodes.begin(), sub.nodes.end());
        }
        first = last;
    }
    if (!upload_shapes(device, ctx, used, top.nodes.size() + own.size(), error)) return false;
    put(ctx, nodes_.buffer.Get(), 0, top.nodes);
    put(ctx, nodes_.buffer.Get(), top.nodes.size(), own);
    // 3. 物 (木の葉の順) と質感
    std::vector<RayInstance> ordered;
    ordered.reserve(top.order.size());
    for (const std::uint32_t i : top.order) {
        RayInstance& instance = ordered.emplace_back(instances[i]);
        instance.node_base = placed[i]->node_base;
        instance.triangle_base = placed[i]->triangle_base;
    }
    HRESULT hr = write(device, ctx, sizeof(RayInstance), ordered.size(), ordered.data(), instances_);
    if (SUCCEEDED(hr)) hr = write(device, ctx, stride, materials.size() / stride, materials.data(), materials_);
    if (FAILED(hr)) {
        error = failed(L"光線で調べる物の一覧を GPU に置けません", hr, ordered.size() * sizeof(RayInstance) + materials.size());
        return false;
    }
    stats.objects = ordered.size();
    stats.bytes = bytes_;
    return true;
}

void RayScene::bind(ID3D11DeviceContext* ctx) const {
    ID3D11ShaderResourceView* srvs[kRaySrvs] = {nodes_.srv.Get(), triangles_.srv.Get(), corners_.srv.Get(), instances_.srv.Get(), materials_.srv.Get()};
    ctx->PSSetShaderResources(kRaySrvFirst, kRaySrvs, srvs);
}

void RayScene::bind_compute(ID3D11DeviceContext* ctx) const {
    ID3D11ShaderResourceView* srvs[kRaySrvs] = {nodes_.srv.Get(), triangles_.srv.Get(), corners_.srv.Get(), instances_.srv.Get(), materials_.srv.Get()};
    ctx->CSSetShaderResources(kRaySrvFirst, kRaySrvs, srvs);
}

void RayScene::unbind(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* none[kRaySrvs] = {};
    ctx->PSSetShaderResources(kRaySrvFirst, kRaySrvs, none);
}

void RayScene::forget(const void* cache_key) {
    std::erase_if(shapes_, [&](const auto& kv) { return kv.second.owner == cache_key; });
}

}  // namespace text3d::win
