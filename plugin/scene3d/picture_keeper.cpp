#include "picture_keeper.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

#include "shader_code.hpp"

namespace scene3d::plugin {

namespace {

using Microsoft::WRL::ComPtr;

// shaders/view_grid.hlsl の cbuffer GridParams のうち、pskeepdepth が使うもの
struct DepthParams {
    float unused[6];
    float near_z;
    float far_z;
    float rest[4];
};
static_assert(sizeof(DepthParams) == 48);
// shaders/enlarge.hlsl の cbuffer EnlargeParams
struct EnlargeParams {
    float to_uv[2];
    float pad[2];
};
static_assert(sizeof(EnlargeParams) == 16);

bool make_texture(ID3D11Device* device, UINT width, UINT height, DXGI_FORMAT format, D3D11_USAGE usage, UINT bind, UINT cpu, ComPtr<ID3D11Texture2D>& out) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = usage;
    td.BindFlags = bind;
    td.CPUAccessFlags = cpu;
    out.Reset();
    return SUCCEEDED(device->CreateTexture2D(&td, nullptr, &out));
}

// 全画面三角形を rtv に描く状態にする (シェーダと入力は、この後に呼ぶ側が決める)
void begin_fullscreen(ID3D11DeviceContext* context, ID3D11VertexShader* vs, ID3D11RenderTargetView* rtv, UINT width, UINT height) {
    context->OMSetRenderTargets(1, &rtv, nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(nullptr);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    context->RSSetViewports(1, &vp);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
}

// t1 の絵を読んで描く。次に描くときに書く先として使えるように、描いた後に外す
void draw_fullscreen(ID3D11DeviceContext* context, ID3D11PixelShader* ps, ID3D11Buffer* cb, ID3D11ShaderResourceView* srv) {
    context->PSSetShader(ps, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &cb);
    context->PSSetShaderResources(1, 1, &srv);
    context->Draw(3, 0);
    srv = nullptr;
    context->PSSetShaderResources(1, 1, &srv);
    ID3D11RenderTargetView* none = nullptr;
    context->OMSetRenderTargets(1, &none, nullptr);
}

bool same_size(ID3D11Texture2D* texture, UINT width, UINT height) {
    if (!texture) return false;
    D3D11_TEXTURE2D_DESC td{};
    texture->GetDesc(&td);
    return td.Width == width && td.Height == height;
}

}  // namespace

bool PictureKeeper::ensure_slot(ID3D11Device* device, Slot& slot, UINT width, UINT height, bool with_depth) {
    if (!same_size(slot.color.Get(), width, height) &&
        !make_texture(device, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, slot.color)) {
        return false;
    }
    return !with_depth || same_size(slot.depth.Get(), width, height) ||
           make_texture(device, width, height, DXGI_FORMAT_R16_UINT, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, slot.depth);
}

// 絵の深度 (サンプル 0) を、グリッドが読む形の R16_UINT に直して depth_out_ へ
bool PictureKeeper::draw_depth(ID3D11Device* device, ID3D11DeviceContext* context, const Depth& depth, UINT width, UINT height) {
    if (!vs_) {
        const D3D_SHADER_MACRO msaa[] = {{"GRID_MSAA", "1"}, {nullptr, nullptr}};
        ComPtr<ID3DBlob> vs, ps[2];
        std::wstring error;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(DepthParams);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (!text3d::win::load_shader("post", "vsmain", "vs_5_0", vs, error) || !text3d::win::load_shader("view_grid", "pskeepdepth", "ps_5_0", ps[0], error) ||
            !text3d::win::load_shader("view_grid", "pskeepdepth", "ps_5_0", ps[1], error, msaa) || FAILED(device->CreateBuffer(&bd, nullptr, &cb_)) ||
            FAILED(device->CreatePixelShader(ps[0]->GetBufferPointer(), ps[0]->GetBufferSize(), nullptr, &ps_[0])) ||
            FAILED(device->CreatePixelShader(ps[1]->GetBufferPointer(), ps[1]->GetBufferSize(), nullptr, &ps_[1])) ||
            FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_))) {
            vs_.Reset();
            return false;
        }
    }
    if (!depth_rtv_ || depth_w_ != width || depth_h_ != height) {
        depth_rtv_.Reset();
        if (!make_texture(device, width, height, DXGI_FORMAT_R16_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, depth_out_) ||
            FAILED(device->CreateRenderTargetView(depth_out_.Get(), nullptr, &depth_rtv_))) {
            return false;
        }
        depth_w_ = width;
        depth_h_ = height;
    }
    DepthParams p{};
    p.near_z = depth.near_z;
    p.far_z = depth.far_z;
    context->UpdateSubresource(cb_.Get(), 0, nullptr, &p, 0, 0);
    begin_fullscreen(context, vs_.Get(), depth_rtv_.Get(), width, height);
    draw_fullscreen(context, ps_[depth.view.samples > 1 ? 1 : 0].Get(), cb_.Get(), depth.view.srv);
    return true;
}

// 縦横半分の絵 (unpacked_ に戻したもの) を、color の大きさに広げて書く
bool PictureKeeper::enlarge(ID3D11DeviceContext* context, const PackedPicture& picture, ID3D11Texture2D* color) {
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!small_.sampler) {
        ComPtr<ID3DBlob> vs, ps;
        std::wstring error;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(EnlargeParams);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (!text3d::win::load_shader("post", "vsmain", "vs_5_0", vs, error) || !text3d::win::load_shader("enlarge", "psenlarge", "ps_5_0", ps, error) ||
            FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &small_.vs)) ||
            FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &small_.ps)) ||
            FAILED(device->CreateBuffer(&bd, nullptr, &small_.cb)) || FAILED(device->CreateSamplerState(&sd, &small_.sampler))) {
            small_ = {};
            return false;
        }
    }
    const auto w = static_cast<UINT>(picture.width), h = static_cast<UINT>(picture.height);
    if (!small_.srv || !same_size(small_.texture.Get(), w, h)) {
        small_.srv.Reset();
        if (!make_texture(device.Get(), w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, small_.texture) ||
            FAILED(device->CreateShaderResourceView(small_.texture.Get(), nullptr, &small_.srv))) {
            return false;
        }
    }
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(color, nullptr, &rtv))) return false;
    context->UpdateSubresource(small_.texture.Get(), 0, nullptr, unpacked_.data(), w * 4, 0);
    D3D11_TEXTURE2D_DESC td{};
    color->GetDesc(&td);
    // 半分の大きさは切り上げなので、大きさが奇数のときは、右と下が半画素はみ出している。倍率は、いつもちょうど 2
    const EnlargeParams p{{0.5f / static_cast<float>(w), 0.5f / static_cast<float>(h)}, {}};
    context->UpdateSubresource(small_.cb.Get(), 0, nullptr, &p, 0, 0);
    begin_fullscreen(context, small_.vs.Get(), rtv.Get(), td.Width, td.Height);
    ID3D11SamplerState* sampler = small_.sampler.Get();
    context->PSSetSamplers(0, 1, &sampler);
    draw_fullscreen(context, small_.ps.Get(), small_.cb.Get(), small_.srv.Get());
    return true;
}

bool PictureKeeper::capture(ID3D11DeviceContext* context, ID3D11Texture2D* color, const std::optional<Depth>& depth, long long frame, const PictureKey& key) {
    if (!context || !color) return false;
    Slot* slot = nullptr;
    {
        const std::lock_guard lock(mutex_);
        for (Slot& s : slots_) {
            if (s.state == State::Free) slot = &s;
        }
    }
    if (!slot) return false;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    D3D11_TEXTURE2D_DESC td{};
    color->GetDesc(&td);
    // 深度の大きさが絵と違う (高品質の縮小など) なら残せない
    if (depth && (!depth->view.srv || depth->view.width != td.Width || depth->view.height != td.Height)) return false;
    if (td.Format != DXGI_FORMAT_B8G8R8A8_UNORM || !ensure_slot(device.Get(), *slot, td.Width, td.Height, depth.has_value())) return false;
    if (depth && !draw_depth(device.Get(), context, *depth, td.Width, td.Height)) return false;
    context->CopyResource(slot->color.Get(), color);
    if (depth) context->CopyResource(slot->depth.Get(), depth_out_.Get());
    context_ = context;
    slot->with_depth = depth.has_value();
    slot->width = static_cast<int>(td.Width);
    slot->height = static_cast<int>(td.Height);
    slot->frame = frame;
    slot->key = key;
    {
        const std::lock_guard lock(mutex_);
        slot->state = State::Reading;
    }
    if (!thread_.joinable()) {
        stop_ = false;
        thread_ = std::thread([this] { run(); });
    }
    return true;
}

int PictureKeeper::pending() const {
    const std::lock_guard lock(mutex_);
    return static_cast<int>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state != State::Free; }));
}

int PictureKeeper::reading() const {
    const std::lock_guard lock(mutex_);
    return static_cast<int>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state == State::Reading; }));
}

void PictureKeeper::unmap(ID3D11DeviceContext* context, Slot& slot) {
    if (slot.color_map.pData) context->Unmap(slot.color.Get(), 0);
    if (slot.depth_map.pData) context->Unmap(slot.depth.Get(), 0);
    slot.color_map = slot.depth_map = {};
}

std::optional<PictureKeeper::Kept> PictureKeeper::take(ID3D11DeviceContext* context, bool wait) {
    const UINT flags = wait ? 0u : static_cast<UINT>(D3D11_MAP_FLAG_DO_NOT_WAIT);
    const auto set_state = [this](Slot& slot, State state) {
        const std::lock_guard lock(mutex_);
        slot.state = state;
        if (state == State::Packing) jobs_.push_back(&slot);
    };
    for (Slot& slot : slots_) {
        {
            const std::lock_guard lock(mutex_);
            if (slot.state != State::Reading) continue;
        }
        HRESULT hr = slot.color_map.pData ? S_OK : context->Map(slot.color.Get(), 0, D3D11_MAP_READ, flags, &slot.color_map);
        if (SUCCEEDED(hr) && slot.with_depth && !slot.depth_map.pData) hr = context->Map(slot.depth.Get(), 0, D3D11_MAP_READ, flags, &slot.depth_map);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
        if (FAILED(hr)) {
            unmap(context, slot);
            set_state(slot, State::Free);
            continue;
        }
        set_state(slot, State::Packing);
        wake_.notify_one();
    }
    std::unique_lock lock(mutex_);
    if (wait) {
        done_.wait(lock, [&] { return std::none_of(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state == State::Packing; }); });
    }
    const auto slot = std::find_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state == State::Packed; });
    if (slot == slots_.end()) return std::nullopt;
    lock.unlock();
    unmap(context, *slot);
    Kept out{slot->frame, slot->key, std::move(slot->picture)};
    slot->picture = {};
    set_state(*slot, State::Free);
    if (out.picture.color.empty()) return std::nullopt;  // メモリが足りずに詰められなかった
    return out;
}

void PictureKeeper::run() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
        if (stop_) return;
        Slot& slot = *jobs_.front();
        jobs_.erase(jobs_.begin());
        lock.unlock();
        KeptPicture picture;
        try {
            picture.color = pack_picture(static_cast<const std::uint8_t*>(slot.color_map.pData), slot.width, slot.height, 4, slot.color_map.RowPitch);
            if (slot.with_depth) {
                picture.depth = pack_picture(static_cast<const std::uint8_t*>(slot.depth_map.pData), slot.width, slot.height, 2, slot.depth_map.RowPitch);
            }
        } catch (...) {
            picture = {};
        }
        lock.lock();
        slot.picture = std::move(picture);
        slot.state = State::Packed;
        done_.notify_all();
    }
}

bool PictureKeeper::show(ID3D11DeviceContext* context, const KeptPicture& picture, ID3D11Texture2D* color) {
    const PackedPicture &c = picture.color, &d = picture.depth;
    if (c.empty() || !color) return false;
    const auto w = static_cast<UINT>(c.width), h = static_cast<UINT>(c.height);
    D3D11_TEXTURE2D_DESC td{};
    color->GetDesc(&td);
    const bool full = td.Width == w && td.Height == h;
    if (!full && (half_of(static_cast<int>(td.Width)) != c.width || half_of(static_cast<int>(td.Height)) != c.height)) return false;
    if (!d.empty() && (!shown_srv_ || shown_w_ != w || shown_h_ != h)) {
        shown_srv_.Reset();
        ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        if (!make_texture(device.Get(), w, h, DXGI_FORMAT_R16_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, shown_depth_) ||
            FAILED(device->CreateShaderResourceView(shown_depth_.Get(), nullptr, &shown_srv_))) {
            return false;
        }
        shown_w_ = w;
        shown_h_ = h;
    }
    unpacked_.resize(std::size_t{w} * h * 4);
    unpack_picture(c, unpacked_.data(), std::size_t{w} * 4);
    if (full) context->UpdateSubresource(color, 0, nullptr, unpacked_.data(), w * 4, 0);
    else if (!enlarge(context, c, color)) return false;
    if (!d.empty()) {
        unpack_picture(d, unpacked_.data(), std::size_t{w} * 2);
        context->UpdateSubresource(shown_depth_.Get(), 0, nullptr, unpacked_.data(), w * 2, 0);
    }
    showing_ = true;
    showing_depth_ = !d.empty();
    return true;
}

view_grid_gpu::GridDepth PictureKeeper::grid_depth() const {
    if (!showing_ || !showing_depth_) return {};
    return {{shown_srv_.Get(), shown_w_, shown_h_, 1}, true};
}

void PictureKeeper::release() {
    if (thread_.joinable()) {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
            jobs_.clear();  // 今詰めている 1 枚が終わるのを待つ
        }
        wake_.notify_all();
        thread_.join();
    }
    for (Slot& slot : slots_) {
        if (context_) unmap(context_.Get(), slot);
        slot = {};
    }
    context_.Reset();
    vs_.Reset();
    for (auto& ps : ps_) ps.Reset();
    cb_.Reset();
    depth_out_.Reset();
    depth_rtv_.Reset();
    shown_depth_.Reset();
    shown_srv_.Reset();
    small_ = {};
    showing_ = showing_depth_ = false;
    std::vector<std::uint8_t>().swap(unpacked_);
}

}  // namespace scene3d::plugin
