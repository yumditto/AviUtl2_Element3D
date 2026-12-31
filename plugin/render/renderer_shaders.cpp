// 描画 (Renderer) のシェーダの用意: 機能ごとの組を、プロセスで 1 回だけ裏のスレッドで作る (docs/code-map.md)
#include "renderer_shaders.hpp"

#include <chrono>
#include <initializer_list>
#include <mutex>
#include <utility>

#include "d3d_renderer.hpp"
#include "shader_code.hpp"

namespace text3d::win {

namespace {

void compile_all(ShaderBlobs& b) {
    const auto t0 = std::chrono::steady_clock::now();

    const D3D_SHADER_MACRO ao_msaa[] = {{"AO_MSAA", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO dof_msaa[] = {{"DOF_MSAA", "1"}, {nullptr, nullptr}};
    if (!load_shader("scene", "vsmain", "vs_5_0", b.vs, b.error) ||
        !load_shader("scene", "psmain", "ps_5_0", b.ps, b.error) ||
        !load_shader("post", "vsmain", "vs_5_0", b.post_vs, b.error) ||
        !load_shader("post", "psmain", "ps_5_0", b.post_ps, b.error) ||
        !load_shader("bloom", "vsmain", "vs_5_0", b.bloom_vs, b.error) ||
        !load_shader("bloom", "psprefilter", "ps_5_0", b.bloom_pre, b.error) ||
        !load_shader("bloom", "psdown", "ps_5_0", b.bloom_down, b.error) ||
        !load_shader("bloom", "psup", "ps_5_0", b.bloom_up, b.error) ||
        !load_shader("bloom", "psglintbright", "ps_5_0", b.glint_bright, b.error) ||
        !load_shader("bloom", "psglintrowmax", "ps_5_0", b.glint_rowmax, b.error) ||
        !load_shader("bloom", "psglintselect", "ps_5_0", b.glint_select, b.error) ||
        !load_shader("bloom", "psglintstreak", "ps_5_0", b.glint_streak, b.error) ||
        !load_shader("ao", "psao", "ps_5_0", b.ao_ps[0], b.error) ||
        !load_shader("ao", "psao", "ps_5_0", b.ao_ps[1], b.error, ao_msaa) ||
        !load_shader("ao", "psaoblur", "ps_5_0", b.ao_blur[0], b.error) ||
        !load_shader("ao", "psaoblur", "ps_5_0", b.ao_blur[1], b.error, ao_msaa) ||
        !load_shader("ao", "psaoapply", "ps_5_0", b.ao_apply, b.error) ||
        !load_shader("dof", "psdofsplit", "ps_5_0", b.dof_split[0], b.error) ||
        !load_shader("dof", "psdofsplit", "ps_5_0", b.dof_split[1], b.error, dof_msaa) ||
        !load_shader("dof", "psdoffar", "ps_5_0", b.dof_far, b.error) ||
        !load_shader("dof", "psdoftile", "ps_5_0", b.dof_tile, b.error) ||
        !load_shader("dof", "psdofspread", "ps_5_0", b.dof_spread, b.error) ||
        !load_shader("dof", "psdofnear", "ps_5_0", b.dof_near, b.error) ||
        !load_shader("dof", "psdofapply", "ps_5_0", b.dof_apply[0], b.error) ||
        !load_shader("dof", "psdofapply", "ps_5_0", b.dof_apply[1], b.error, dof_msaa) ||
        !load_shader("background", "vsmain", "vs_5_0", b.background_vs, b.error) ||
        !load_shader("background", "psbackground", "ps_5_0", b.background_ps, b.error) ||
        !load_shader("shadow", "vsshadow", "vs_5_0", b.shadow_vs, b.error)) {
        return;
    }
    b.compile_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void compile_textured(TextureBlobs& b) {
    const D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {nullptr, nullptr}};
    if (load_shader("scene", "psmain", "ps_5_0", b.scene_ps, b.error, defines) &&
        load_shader("shadow", "vsshadowmask", "vs_5_0", b.shadow_vs, b.error, defines)) {
        load_shader("shadow", "psshadowmask", "ps_5_0", b.shadow_ps, b.error, defines);
    }
}

void compile_styled(StyleBlobs& b) {
    const D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {nullptr, nullptr}};
    load_shader("scene", "psmain", "ps_5_0", b.scene_ps, b.error, defines);
}

std::mutex g_blob_mutex;
std::shared_future<std::shared_ptr<const TextureBlobs>> g_texture_blobs;
std::shared_future<std::shared_ptr<const StyleBlobs>> g_style_blobs;
std::shared_future<std::shared_ptr<const RayBlobs>> g_ray_blobs;
std::shared_future<std::shared_ptr<const CrystalBlobs>> g_crystal_blobs;
std::shared_future<std::shared_ptr<const ReflectBlobs>> g_reflect_blobs;
std::shared_future<std::shared_ptr<const FogBlobs>> g_fog_blobs;
std::shared_future<std::shared_ptr<const VolumeBlobs>> g_volume_blobs;
std::shared_future<std::shared_ptr<const MotesBlobs>> g_motes_blobs;
std::shared_future<std::shared_ptr<const ShaderBlobs>> g_blobs;

}  // namespace

std::shared_future<std::shared_ptr<const TextureBlobs>> texture_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_texture_blobs.valid()) {
        g_texture_blobs = std::async(std::launch::async, [] {
                              auto b = std::make_shared<TextureBlobs>();
                              compile_textured(*b);
                              return std::shared_ptr<const TextureBlobs>(std::move(b));
                          }).share();
    }
    return g_texture_blobs;
}

const LensBlobs& lens_blobs() {
    static const LensBlobs blobs = [] {
        LensBlobs b;
        const D3D_SHADER_MACRO defines[] = {{"LENS", "1"}, {nullptr, nullptr}};
        if (load_shader("scene", "vsmain", "vs_5_0", b.vs, b.error, defines) &&
            load_shader("dof", "psdofadd", "ps_5_0", b.add_ps, b.error)) {
            load_shader("dof", "psdofmean", "ps_5_0", b.mean_ps, b.error);
        }
        return b;
    }();
    return blobs;
}

std::shared_future<std::shared_ptr<const StyleBlobs>> style_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_style_blobs.valid()) {
        g_style_blobs = std::async(std::launch::async, [] {
                            auto b = std::make_shared<StyleBlobs>();
                            compile_styled(*b);
                            return std::shared_ptr<const StyleBlobs>(std::move(b));
                        }).share();
    }
    return g_style_blobs;
}

std::shared_future<std::shared_ptr<const RayBlobs>> ray_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_ray_blobs.valid()) {
        g_ray_blobs = std::async(std::launch::async, [] {
                          static constexpr D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"RAYS", "1"}, {nullptr, nullptr}};
                          // 光線の先の文字の効果を、表から引く版 (M2-79)
                          static constexpr D3D_SHADER_MACRO hits[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"RAYS", "1"}, {"RAY_HITS", "1"}, {nullptr, nullptr}};
                          auto b = std::make_shared<RayBlobs>();
                          std::wstring trace_error;
                          std::future<bool> trace = std::async(std::launch::async, [&] {
                              return load_shader("scene", "csraytrace", "cs_5_0", b->trace_cs, trace_error, hits) &&
                                     load_shader("scene", "csraylist", "cs_5_0", b->list_cs, trace_error, defines) &&
                                     load_shader("scene", "psraymix", "ps_5_0", b->mix_ps, trace_error, defines);
                          });
                          load_shader("scene", "psrays", "ps_5_0", b->surface_ps, b->error, defines);
                          if (!trace.get() && b->error.empty()) b->error = trace_error;
                          if (b->error.empty()) {
                              for (const auto& [entry, blob] : std::initializer_list<std::pair<const char*, ComPtr<ID3DBlob>*>>{
                                       {"psraynoise", &b->noise_ps}, {"psraystop", &b->stop_ps}, {"psrayhide", &b->hide_ps},
                                       {"psrayadd", &b->add_ps}, {"psraymean", &b->mean_ps}}) {
                                  if (!load_shader("ray_stop", entry, "ps_5_0", *blob, b->error)) break;
                              }
                          }
                          return std::shared_ptr<const RayBlobs>(std::move(b));
                      }).share();
    }
    return g_ray_blobs;
}

std::shared_future<std::shared_ptr<const CrystalBlobs>> crystal_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_crystal_blobs.valid()) {
        g_crystal_blobs = std::async(std::launch::async, [] {
                              static constexpr D3D_SHADER_MACRO defines[] = {{"CRYSTAL", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO splat[] = {{"CAUSTICS", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO photons[] = {{"CAUSTICS", "1"}, {"PHOTONS", "1"}, {nullptr, nullptr}};
                              auto b = std::make_shared<CrystalBlobs>();
                              std::future<void> caustics = std::async(std::launch::async, [&] {
                                  if (load_shader("scene", "csphotons", "cs_5_0", b->photon_cs, b->caustic_error, photons) &&
                                      load_shader("scene", "vssplat", "vs_5_0", b->splat_vs, b->caustic_error, splat)) {
                                      load_shader("scene", "pssplat", "ps_5_0", b->splat_ps, b->caustic_error, splat);
                                  }
                              });
                              load_shader("scene", "cscrystal", "cs_5_0", b->cs, b->error, defines);
                              caustics.get();
                              return std::shared_ptr<const CrystalBlobs>(std::move(b));
                          }).share();
    }
    return g_crystal_blobs;
}

std::shared_future<std::shared_ptr<const ReflectBlobs>> reflect_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_reflect_blobs.valid()) {
        g_reflect_blobs = std::async(std::launch::async, [] {
                              static constexpr D3D_SHADER_MACRO surface[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"REFLECT_SURFACE", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO draw[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"REFLECT_DRAW", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO trace[] = {{"REFLECT", "1"}, {nullptr, nullptr}};
                              auto b = std::make_shared<ReflectBlobs>();
                              std::wstring draw_error, trace_error;
                              std::future<bool> drawn = std::async(std::launch::async, [&] {
                                  return load_shader("scene", "psmain", "ps_5_0", b->draw_ps, draw_error, draw);
                              });
                              std::future<bool> traced = std::async(std::launch::async, [&] {
                                  return load_shader("scene", "csreflect", "cs_5_0", b->trace_cs, trace_error, trace) &&
                                         load_shader("scene", "csreflectblur", "cs_5_0", b->blur_cs, trace_error, trace);
                              });
                              load_shader("scene", "psreflect", "ps_5_0", b->surface_ps, b->error, surface);
                              if (!drawn.get() && b->error.empty()) b->error = draw_error;
                              if (!traced.get() && b->error.empty()) b->error = trace_error;
                              return std::shared_ptr<const ReflectBlobs>(std::move(b));
                          }).share();
    }
    return g_reflect_blobs;
}

std::shared_future<std::shared_ptr<const FogBlobs>> fog_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_fog_blobs.valid()) {
        g_fog_blobs = std::async(std::launch::async, [] {
                          static constexpr D3D_SHADER_MACRO volume[] = {{"FOG_VOLUME", "1"}, {nullptr, nullptr}};
                          static constexpr D3D_SHADER_MACRO ao[] = {{"AO_FOG", "1"}, {nullptr, nullptr}};
                          static constexpr D3D_SHADER_MACRO ao_msaa[] = {{"AO_FOG", "1"}, {"AO_MSAA", "1"}, {nullptr, nullptr}};
                          auto b = std::make_shared<FogBlobs>();
                          if (load_shader("scene", "csfog", "cs_5_0", b->cs, b->error, volume) &&
                              load_shader("scene", "csfogsum", "cs_5_0", b->sum_cs, b->error, volume) &&
                              load_shader("fog_screen", "psfogback", "ps_5_0", b->back_ps, b->error) &&
                              load_shader("fog_screen", "psfogray", "ps_5_0", b->ray_ps, b->error) &&
                              load_shader("ao", "psaofog", "ps_5_0", b->ao_ps[0], b->error, ao)) {
                              load_shader("ao", "psaofog", "ps_5_0", b->ao_ps[1], b->error, ao_msaa);
                          }
                          return std::shared_ptr<const FogBlobs>(std::move(b));
                      }).share();
    }
    return g_fog_blobs;
}

std::shared_future<std::shared_ptr<const VolumeBlobs>> volume_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_volume_blobs.valid()) {
        g_volume_blobs = std::async(std::launch::async, [] {
                             static constexpr D3D_SHADER_MACRO defines[] = {{"VOLUME", "1"}, {nullptr, nullptr}};
                             auto b = std::make_shared<VolumeBlobs>();
                             const auto build = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
                                 return load_shader("scene", entry, target, out, b->error, defines);
                             };
                             if (build("csvolume", "cs_5_0", b->cs) && build("csvolumelight", "cs_5_0", b->light_cs) &&
                                 build("vsvolume", "vs_5_0", b->vs) && build("psvolume", "ps_5_0", b->ps) && build("psvolumedepth", "ps_5_0", b->depth_ps)) {
                                 b->pattern = volume_noise_image();
                             }
                             return std::shared_ptr<const VolumeBlobs>(std::move(b));
                         }).share();
    }
    return g_volume_blobs;
}

std::shared_future<std::shared_ptr<const MotesBlobs>> motes_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_motes_blobs.valid()) {
        g_motes_blobs = std::async(std::launch::async, [] {
                            static constexpr D3D_SHADER_MACRO defines[] = {{"MOTES", "1"}, {nullptr, nullptr}};
                            auto b = std::make_shared<MotesBlobs>();
                            const auto build = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
                                return load_shader("scene", entry, target, out, b->error, defines);
                            };
                            build("csmotes", "cs_5_0", b->cs) && build("vsmotes", "vs_5_0", b->vs) && build("psmotes", "ps_5_0", b->ps) &&
                                build("psmotesalpha", "ps_5_0", b->alpha_ps);
                            return std::shared_ptr<const MotesBlobs>(std::move(b));
                        }).share();
    }
    return g_motes_blobs;
}

std::shared_future<std::shared_ptr<const ShaderBlobs>> shader_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_blobs.valid()) {
        g_blobs = std::async(std::launch::async, [] {
                      auto b = std::make_shared<ShaderBlobs>();
                      compile_all(*b);
                      return std::shared_ptr<const ShaderBlobs>(std::move(b));
                  }).share();
    }
    return g_blobs;
}

void warm_up_shaders() {
    shader_blobs_future();
    texture_blobs_future();
}

void warm_up_style_shaders() { style_blobs_future(); }

void warm_up_ray_shaders() {
    try {
        ray_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

void warm_up_crystal_shaders() {
    try {
        crystal_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool crystal_shaders_ready() {
    const std::shared_future<std::shared_ptr<const CrystalBlobs>> b = crystal_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_reflection_shaders() {
    try {
        reflect_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool reflection_shaders_ready() {
    const std::shared_future<std::shared_ptr<const ReflectBlobs>> b = reflect_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_fog_shaders() {
    try {
        fog_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool fog_shaders_ready() {
    const std::shared_future<std::shared_ptr<const FogBlobs>> b = fog_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_volume_shaders() {
    try {
        volume_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool volume_shaders_ready() {
    const std::shared_future<std::shared_ptr<const VolumeBlobs>> b = volume_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_motes_shaders() {
    try {
        motes_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool motes_shaders_ready() {
    const std::shared_future<std::shared_ptr<const MotesBlobs>> b = motes_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

}  // namespace text3d::win
