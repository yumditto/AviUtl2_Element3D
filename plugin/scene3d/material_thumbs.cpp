#include "material_thumbs.hpp"

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

#include "scene3d/material_preview.hpp"

namespace scene3d::plugin {

namespace {
// これだけのフレーム使われなかった絵を捨てる (一覧を閉じた・質感を消した)
constexpr std::uint64_t kForgetFrames = 600;
}  // namespace

ImTextureID MaterialThumbnails::get(const std::string& slot, const Scene& preview, int size) {
    Entry& e = entries_[slot];
    e.used = frame_;
    size = std::max(size, 1);
    // 鍵を作るのは画面を描くときだけ (入力が無ければ描かない)。質感 1 つの小さな JSON
    std::string key = material_preview_key(preview);
    if (key != e.want || size != e.want_size) {
        e.want = std::move(key);
        e.want_size = size;
        e.scene = preview;
        pending_ = std::max(pending_, 1);  // 次のフレームで描く (マウスが止まっていても画面を描き直す)
    }
    return e.srv ? static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(e.srv.Get())) : ImTextureID{};
}

bool MaterialThumbnails::draw(ID3D11Device* device, GlyphSourceFactory* glyphs, Entry& e) {
    e.key = e.want;  // 描けなくても同じ絵を何度も試さない
    if (!e.tex || e.size != e.want_size) {
        // 大きさが変わったら作り直す (前の絵は前のフレームの描画で使い終わっている)
        e.tex.Reset();
        e.srv.Reset();
        e.size = e.want_size;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(e.want_size);
        td.Height = static_cast<UINT>(e.want_size);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &e.tex))) return false;
        if (FAILED(device->CreateShaderResourceView(e.tex.Get(), nullptr, &e.srv))) {
            e.tex.Reset();
            return false;
        }
    }
    SceneRenderInput in;
    in.scene = &e.scene;
    in.owner = this;
    in.quality.msaa = 4;
    in.quality.ssaa = 2;  // 小さな絵なので縮小で縁をなめらかに
    in.quality.shadow_map = 1024;
    in.quality.crystal = e.scene.render.preview.crystal;
    in.wait_shaders = false;
    in.guard = text3d::win::StateGuard::Manual;  // エディタのデバイス
    in.shape_of = [&](const Object& o) -> std::shared_ptr<const BuiltShape> {
        if (!glyphs) return nullptr;
        const int k = o.type == ObjectType::Text ? 2 : o.shape.kind == BasicShapeKind::Box ? 1 : o.shape.kind == BasicShapeKind::Gem ? 3 : 0;
        return builders_[k].get(o, ShapeQuality::Final, *glyphs);
    };
    SceneRenderReport report;
    const bool ok = renderer_.render(e.tex.Get(), in, report);
    e.waiting = report.render.crystal_pending;
    return ok;
}

bool MaterialThumbnails::render_pending(ID3D11Device* device, GlyphSourceFactory* glyphs, double budget_ms) {
    ++frame_;
    if (!device) return false;
    // しばらく使われなかった絵を捨てる
    std::erase_if(entries_, [&](const auto& kv) { return frame_ - kv.second.used > kForgetFrames; });
    // 描く順: 右の設定のプレビュー → 最近使われたもの
    const bool ready = waiting_ && text3d::win::crystal_shaders_ready();
    std::vector<Entry*> todo;
    for (auto& [slot, e] : entries_) {
        if (ready && std::exchange(e.waiting, false)) e.key.clear();
        if (e.key != e.want || e.size != e.want_size) todo.push_back(&e);
    }
    const auto preview = entries_.find("preview");
    const Entry* first = preview == entries_.end() ? nullptr : &preview->second;
    std::sort(todo.begin(), todo.end(), [&](const Entry* a, const Entry* b) {
        const bool pa = a == first, pb = b == first;
        if (pa != pb) return pa;
        return a->used > b->used;
    });
    const auto t0 = std::chrono::steady_clock::now();
    bool drew = false;
    std::size_t done = 0;
    for (Entry* e : todo) {
        if (done > 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > budget_ms) break;
        drew |= draw(device, glyphs, *e);
        ++done;
    }
    pending_ = static_cast<int>(todo.size() - done);
    waiting_ = std::any_of(entries_.begin(), entries_.end(), [](const auto& kv) { return kv.second.waiting; });
    return drew;
}

void MaterialThumbnails::refresh() {
    for (auto& [slot, e] : entries_) e.key.clear();
}

void MaterialThumbnails::reset() {
    entries_.clear();
    renderer_.reset();
    pending_ = 0;
    waiting_ = false;
}

}  // namespace scene3d::plugin
