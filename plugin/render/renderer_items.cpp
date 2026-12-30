// 描画 (Renderer) の物の描き方: 質感ごとの描く範囲 (plan_item)、シーンの定数、不透明から透ける物までの順番 (draw_items) (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>

#include "text3d/crystal_light.hpp"
#include "text3d/reflection.hpp"

namespace text3d::win {

namespace {

void put_styles(GpuStyle* out, const FaceMaterials& f) {  // 面の並びは face_material_slot
    out[0] = to_gpu_style(f.front);
    out[1] = to_gpu_style(f.bevel);
    out[2] = to_gpu_style(f.side);
    out[3] = to_gpu_style(f.back);
}

}  // namespace

bool Renderer::traces_reflections(const FrameParams& params) {
    return params.reflection > kReflectionOff && params.view_mode == 0 && !ray_traced(params);
}
bool Renderer::traces_crystals(const FrameParams& params) { return params.crystal > kCrystalOff && params.view_mode == 0 && !ray_traced(params); }

Renderer::ItemPlan Renderer::plan_item(const DrawItem& item, MeshBuffer& mb, const FrameParams& params) {
    ItemPlan plan;
    const UINT total = mb.ib ? mb.index_count : mb.count;
    // 半透明の文字 (文字アニメ) は 3 頂点ずつの並びのときだけ。その前までを範囲ごとに描く
    const bool has_translucent = !mb.ib && item.translucent && !item.translucent->empty();
    plan.limit = has_translucent ? std::min(total, item.translucent->front().first) : total;
    const MeshMaterials& mats = item.materials ? *item.materials : params.materials;
    const bool crystal = traces_crystals(params) && !item.shadow_only;
    SlotStates states = slot_states(mats, crystal);
    if (crystal && item.text_effects) {
        // 文字ごとの質感・底まで切った溝の底だけがクリスタルのときも、その面を含む枠で中を通る光を使う (使うかは画素ごとに質感で分かれる)
        for (const LetterMaterial& l : params.letter_materials) {
            const PbrMaterial* faces[4] = {&l.materials.front, &l.materials.bevel, &l.materials.side, &l.materials.back};
            for (std::size_t face = 0; face < 4 && !params.letter_ids.empty(); ++face) {
                states[face].refract = states[face].refract || light_passes(*faces[face]);
            }
        }
        for (std::size_t layer = 0; layer < params.side_grooves.size(); ++layer) {
            const SideGrooveParams& g = params.side_grooves[layer];
            const SideGrooveInlay& inlay = params.groove_inlays[layer];
            const bool inner = inlay.from_inner && layer > 0;
            if (g.count > 0 && g.cut && (inner ? states[layer * 4 - 2].refract : light_passes(inlay.material))) states[layer * 4 + 2].refract = true;
        }
    }
    plan.states = states;
    for (const SegmentState& st : states) {
        plan.letters_cull = plan.letters_cull && st.cull;
        plan.refract = plan.refract || st.refract;
    }
    if (item.ranges && item.range_materials) {
        for (const PbrMaterial& m : *item.range_materials) plan.refract = plan.refract || draw_state(m, crystal).refract;
    }
    // 影だけ・検証用の絵は質感を描かない。レイトレーシングは、後ろの絵の写しでなく光線で屈折させる
    if (item.shadow_only || params.view_mode != 0 || ray_traced(params)) plan.refract = false;
    if (!item.shadow_only && params.view_mode == 0) {
        plan.styled = styled(mats.text) || std::any_of(mats.borders.begin(), mats.borders.end(), [](const FaceMaterials& f) { return styled(f); });
        if (item.text_effects) {
            for (const LetterMaterial& l : params.letter_materials) plan.styled = plan.styled || styled(l.materials);
            for (const SideGrooveInlay& g : params.groove_inlays) plan.styled = plan.styled || styled(g.material);
        }
    }
    if (traces_reflections(params) && !item.shadow_only) {
        // ほかの物が映り込む面があるか。中を通る光を追うクリスタルは、面の映り込みもそちらで足す (crystal.hlsl)
        const auto shiny = [&](const PbrMaterial& m) { return m.opacity > 0.0f && reflects_objects(m) && !(crystal && light_passes(m)); };
        const auto shiny_faces = [&](const FaceMaterials& f) { return shiny(f.front) || shiny(f.bevel) || shiny(f.side) || shiny(f.back); };
        plan.reflect = shiny_faces(mats.text) || std::any_of(mats.borders.begin(), mats.borders.end(), shiny_faces);
        if (item.text_effects) {
            for (const LetterMaterial& l : params.letter_materials) plan.reflect = plan.reflect || (!params.letter_ids.empty() && shiny_faces(l.materials));
            for (const SideGrooveInlay& g : params.groove_inlays) plan.reflect = plan.reflect || shiny(g.material);
        }
        if (item.ranges && item.range_materials) {
            plan.reflect = plan.reflect || std::any_of(item.range_materials->begin(), item.range_materials->end(), shiny);
        }
    }
    if (plan.refract) {
        // 屈折した先が届く距離 = 一番厚い質感の厚み
        const auto reach = [&plan](const PbrMaterial& m) {
            if (refracts_scene(m)) plan.refract_reach = std::max(plan.refract_reach, m.thickness);
        };
        const auto reach_faces = [&reach](const FaceMaterials& f) {
            for (const PbrMaterial* m : {&f.front, &f.bevel, &f.side, &f.back}) reach(*m);
        };
        reach_faces(mats.text);
        for (const FaceMaterials& f : mats.borders) reach_faces(f);
        if (item.ranges && item.range_materials) {
            for (const PbrMaterial& m : *item.range_materials) reach(m);
        }
    }
    if (has_translucent && letters_need_slots(states)) {
        plan.letters_by_slot = ensure_letters_order(item, mb);
        if (plan.letters_by_slot) {
            for (const SegmentState& st : states) {
                plan.any_clip = plan.any_clip || st.clip;
                plan.any_hidden = plan.any_hidden || st.pass == DrawPass::Hidden;  // 影も枠ごとに描く
            }
        }
    }
    std::vector<DrawSegment> segs;
    const bool by_range = item.ranges && !item.ranges->empty() && item.range_materials &&
                          (!item.range_materials->empty() || std::any_of(item.ranges->begin(), item.ranges->end(),
                                                                         [](const MaterialRange& r) { return r.double_sided; }));
    if (by_range) {
        // 塊に質感の番号を持つ形 (読み込んだモデル): 塊の並びのまま質感ごとに
        segs = plan_range_segments(*item.ranges, *item.range_materials, kMeshMaterialSlots, plan.limit, states.front(), crystal);
    } else if (slot_states_uniform(states) || plan.limit == 0) {
        segs.push_back({0, plan.limit, kSlotMaterial, states.front(), false});  // 今までどおり 1 回で
    } else {
        const SlotSort* sort = nullptr;
        SlotSort view;
        if (ensure_slot_order(item, mb, plan.limit)) {
            view.start = mb.slot_start;
            view.present = mb.slot_present;
            sort = &view;
        }
        if (sort) {
            segs = plan_slot_segments(states, plan.limit, sort);
        } else {
            segs.push_back({0, plan.limit, kSlotMaterial, states.front(), false});  // 作れなければ 1 回で (前面の描き方)
        }
    }
    plan.any_styled = plan.styled;
    if (by_range && !item.shadow_only && params.view_mode == 0) {
        for (const PbrMaterial& m : *item.range_materials) plan.any_styled = plan.any_styled || styled(m);
    }
    for (const DrawSegment& seg : segs) {
        plan.any_hidden = plan.any_hidden || seg.state.pass == DrawPass::Hidden;
        plan.any_clip = plan.any_clip || seg.state.clip;
    }
    plan.segments = order_segments(std::move(segs), item.blend);
    return plan;
}

// 外接直方体を行列で動かした外接直方体
static Bounds transformed(const Mat4& m, const Bounds& b) {
    Bounds out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec4 p = m * Vec4{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f};
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

std::size_t Renderer::draw_translucent(ID3D11DeviceContext* ctx, const DrawItem& item, const MeshBuffer& mb, const ItemPlan& plan,
                                       const FrameParams& params, SceneCopyTracker& copies, RenderReport& report) {
    // 奥から順に並べる (視点からの距離 = クリップ座標の w)
    const Mat4 wvp = params.view_proj * item.world;
    std::vector<std::pair<float, std::size_t>> order;
    order.reserve(item.translucent->size());
    for (std::size_t i = 0; i < item.translucent->size(); ++i) {
        const TranslucentRange& r = (*item.translucent)[i];
        if (r.count == 0 || r.first + r.count > mb.count) continue;
        const Vec4 c = wvp * Vec4{r.center.x, r.center.y, r.center.z, 1.0f};
        order.emplace_back(c.w, i);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

    // 文字ごとに: 1) 深度だけ書く 2) 一番手前の面 (深度が同じ所) だけ色を重ねる。
    // 文字の奥の面や重なったベベルが透けて二重に見えないよう、文字全体を 1 枚の板のように薄くする
    const bool by_slot = plan.letters_by_slot && params.view_mode == 0;
    if (by_slot) ctx->IASetIndexBuffer(mb.letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    std::size_t triangles = 0;
    for (const auto& [depth, index] : order) {
        (void)depth;
        const TranslucentRange& r = (*item.translucent)[index];
        // 画像で切り抜く面は、深度も切り抜いて書く
        const auto draw_letter = [&](bool color) {
            if (!by_slot) {
                ctx->PSSetShader(color ? color_shader(ctx, plan.styled, 0, params) : nullptr, nullptr, 0);
                draw(ctx, r.count, r.first, false);
                return;
            }
            for_letter_groups(mb, plan, index, [&](UINT first, UINT count, const SegmentState& state) {
                ctx->RSSetState(state.cull && params.culling ? rs_cull_.Get() : rs_nocull_.Get());
                ID3D11PixelShader* ps = nullptr;
                if (color) {
                    ps = color_shader(ctx, plan.styled, state.textures, params);
                } else if (state.clip && bind_textures(ctx, state.textures, params)) {
                    ps = scene_tex_ps_.Get();
                }
                ctx->PSSetShader(ps, nullptr, 0);
                draw(ctx, count, first, true);
            });
        };
        // 後ろの物を屈折させる文字 (M1-6): 重なる物を描いた後なら写しを取り直す。混ぜた結果をシェーダが出すので上書きする
        if (plan.refract) {
            const Bounds world = item.deform_count > 0 || item.copies ? item.bounds : transformed(item.world, r.bounds);
            if (copies.needs_copy(item_rect(params, world, plan.refract_reach))) copy_scene(ctx, report);
            copies.drawn(item_rect(params, world, 0.0f));
        }
        ctx->OMSetBlendState(blend_no_color_.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        draw_letter(false);
        ctx->OMSetBlendState(plan.refract ? nullptr : blend_premultiplied_.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_equal_.Get(), 0);
        draw_letter(true);
        triangles += r.count / 3 * std::size_t{copies_};
    }
    // 次の DrawItem のために不透明の状態へ戻す
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->PSSetShader(scene_ps_.Get(), nullptr, 0);
    return triangles;
}

// ライトを定数に写す
void put_lights(SceneConstants& c, const FrameParams& params, bool shadows) {
    const int slice_count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    c.light_count = static_cast<std::uint32_t>(std::min<std::size_t>(params.lights.size(), kMaxSceneLights));
    for (std::uint32_t li = 0; li < c.light_count; ++li) {
        c.lights[li] = to_gpu(params.lights[li]);
        if (!shadows || c.lights[li].shadow_first >= slice_count) c.lights[li].shadow_first = -1;
        if (params.lights[li].profile >= static_cast<int>(params.light_profiles.size())) c.lights[li].flags &= 0xffffu;
    }
}

// 物を奥行きと一緒に描く (不透明 → 透けて見える物の順。環境を背景に敷く)
void Renderer::draw_items(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                          const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                          RenderReport& report) {
    SceneCopyTracker copies;
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (ray_) {
        // レイトレーシング (M2-34): 色の代わりに、最初に見える面を 8 枚の絵に書く。αが 0 の所は何も無い (ほかの 7 枚は読まない)
        ID3D11RenderTargetView* targets[kRayTargets];
        for (std::size_t i = 0; i < kRayTargets; ++i) targets[i] = ray_targets_[i].rtv.Get();
        if (ray_->band == 0) {
            ctx->ClearRenderTargetView(targets[0], clear);
            ctx->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            if (ray_->hide) {  // 粒が消えた画素は、奥行きを一番手前にしておくと何も描かれず、光線も出ない (αが 0 のまま)
                begin_glow_passes(ctx);
                ctx->OMSetRenderTargets(0, nullptr, dsv_.Get());
                ctx->OMSetDepthStencilState(ds_ray_hide_.Get(), 0);
                const D3D11_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
                ctx->RSSetViewports(1, &whole);
                ctx->PSSetShaderResources(2, 1, &ray_->hide);
                ctx->PSSetShader(ray_hide_ps_.Get(), nullptr, 0);
                if (ray_->hidden) ctx->Begin(ray_->hidden);
                ctx->Draw(3, 0);
                if (ray_->hidden) ctx->End(ray_->hidden);
            }
        }
        ctx->OMSetRenderTargets(static_cast<UINT>(kRayTargets), targets, dsv_.Get());
        const LONG top = static_cast<LONG>(height_) * ray_->band / ray_->bands, bottom = static_cast<LONG>(height_) * (ray_->band + 1) / ray_->bands;
        const D3D11_RECT band{0, top, static_cast<LONG>(width_), bottom};
        ctx->RSSetScissorRects(1, &band);
    } else {
        // MSAA + 深度で描く (HDR, R16G16B16A16_FLOAT)
        ID3D11RenderTargetView* scene_rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->ClearRenderTargetView(scene_rtv, clear);
        ctx->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->OMSetRenderTargets(1, &scene_rtv, dsv_.Get());
    }
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ID3D11RasterizerState* rs_nocull = ray_ ? rs_ray_nocull_.Get() : rs_nocull_.Get();
    ID3D11RasterizerState* rs_default = !params.culling ? rs_nocull : ray_ ? rs_ray_cull_.Get() : rs_cull_.Get();
    // 物を描く状態 (背景を敷いた後にも付け直す)
    ID3D11ShaderResourceView* scene_srvs[4] = {env_srv_.Get(), shadows && !ray_ ? shadow_srv_.Get() : nullptr,
                                               refraction ? copy_srv_.Get() : nullptr, env_mirror_srv_.Get()};
    const auto bind_scene = [&] {
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        ctx->RSSetState(rs_default);
        ctx->IASetInputLayout(lens_ ? lens_layout_.Get() : layout_.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(lens_ ? lens_vs_.Get() : scene_vs_.Get(), nullptr, 0);
        ctx->PSSetShader(ray_ ? ray_surface_ps_.Get() : scene_ps_.Get(), nullptr, 0);
        ctx->GSSetShader(nullptr, nullptr, 0);
        ctx->HSSetShader(nullptr, nullptr, 0);
        ctx->DSSetShader(nullptr, nullptr, 0);
        ID3D11Buffer* cb = scene_cb_.Get();
        ctx->VSSetConstantBuffers(0, 1, &cb);
        if (lens_) {
            ID3D11Buffer* lens_cb = lens_cb_.Get();
            ctx->VSSetConstantBuffers(kLensCb, 1, &lens_cb);
        }
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ID3D11Buffer* shadows_cb = shadows_cb_.Get();
        ctx->PSSetConstantBuffers(1, 1, &shadows_cb);
        ctx->PSSetShaderResources(0, 4, scene_srvs);
        ID3D11SamplerState* scene_smp[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->PSSetSamplers(0, 3, scene_smp);
        ID3D11SamplerState* mirror_smp = env_mirror_sampler_.Get();
        ctx->PSSetSamplers(kMirrorSampler, 1, &mirror_smp);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->PSSetShaderResources(kProfileSrv, 1, &profiles);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 置かなければ 0 (集光模様なし)
        ctx->PSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx);
        if (ray_) {
            ID3D11Buffer* rays_cb = rays_cb_.Get();
            ctx->PSSetConstantBuffers(kRaysCb, 1, &rays_cb);
            ray_scene_.bind(ctx);
        }
    };
    bind_scene();
    // 範囲ごとの質感 (b2)。初めは使わない (頂点の面の枠の値)
    // refract: 後ろの絵の写しを読む (M1-6)
    bool range_active = true;
    // reflect: 映り込み (M2-39。scene.hlsl の range_reflect)
    const auto set_range = [&](const PbrMaterial* m, bool refract, std::uint32_t reflect = 0) {
        if (!m && !refract && reflect == 0 && !range_active) return;
        D3D11_MAPPED_SUBRESOURCE rm{};
        if (FAILED(ctx->Map(range_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &rm))) return;
        RangeConstants rc{};
        if (m) {
            rc.material = to_gpu(*m);
            rc.style = to_gpu_style(*m);
        }
        rc.use = m ? 1u : 0u;
        rc.refract = !refract ? 0u : traces_crystals(params) ? 2u : 1u;
        rc.reflect = reflect;
        std::memcpy(rm.pData, &rc, sizeof(rc));
        ctx->Unmap(range_cb_.Get(), 0);
        range_active = m != nullptr || refract || reflect != 0;
    };
    // 画像のある質感 (M1-5) は画像を読む版、標準でない種類 (M2-26) は種類も描く版のシェーダで描く
    ID3D11PixelShader* scene_shader = ray_ ? ray_surface_ps_.Get() : scene_ps_.Get();  // 今置いてある版
    const auto set_shader = [&](ID3D11PixelShader* ps) {
        if (ps == scene_shader) return;
        ctx->PSSetShader(ps, nullptr, 0);
        scene_shader = ps;
    };
    set_range(nullptr, false);
    ID3D11Buffer* range_cb = range_cb_.Get();
    ctx->PSSetConstantBuffers(2, 1, &range_cb);
    const bool reflections = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.reflect; });
    if (ray_ || reflections || std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.any_styled; })) {
        ID3D11Buffer* styles_cb = styles_cb_.Get();
        ctx->PSSetConstantBuffers(4, 1, &styles_cb);
    }

    // 1 フレームで同じ値 (カメラ・ライト・効果・文字の質感の効果) は先に 1 回だけ詰める (S4-8)。
    // 以前は物ごとに全部を詰め直していたので、物が多いと CPU の時間が物の数 × 約 7.6KB 分かかっていた。
    // text_base = 文字用、plain_base = 文字でないもの (基本図形・モデル) 用 (文字の質感の効果を当てない)
    auto text_base = std::make_unique<SceneConstants>();
    {
        SceneConstants& c = *text_base;
        c.eye[0] = params.eye.x;
        c.eye[1] = params.eye.y;
        c.eye[2] = params.eye.z;
        c.exposure = params.exposure;
        c.env_rotation = degrees_to_radians(params.env_rotation_deg);
        c.env_intensity = params.env_intensity;
        {
            const EnvAdjust adjust = sanitized(params.env_adjust);
            const Mat3 tilt = environment_tilt(adjust);
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) c.env_tilt[row][col] = tilt.m[row][col];
            }
            c.env_tint[0] = adjust.tint.x;
            c.env_tint[1] = adjust.tint.y;
            c.env_tint[2] = adjust.tint.z;
            c.env_saturation = adjust.saturation;
            c.env_contrast = adjust.contrast;
            c.env_inv_average = env_inv_average_;
            c.env_reflection = adjust.reflection;
            c.env_diffuse = adjust.diffuse;
            c.env_flags = (adjust.tilts() ? 1u : 0u) | (adjust.colors() ? 2u : 0u);
        }
        c.view_mode = static_cast<std::uint32_t>(params.view_mode);
        c.env_max_level = env_max_level_;
        copy_matrix(c.view_proj, params.view_proj);
        c.copy_info[0] = 1.0f / static_cast<float>(width_);
        c.copy_info[1] = 1.0f / static_cast<float>(height_);
        c.copy_info[2] = std::floor(std::log2(static_cast<float>(std::max(width_, height_))));
        c.copy_info[3] = static_cast<float>(width_);
        const InnerFrame frame = inner_frame(params);
        c.frame_info[0] = static_cast<float>(frame.x);
        c.frame_info[1] = static_cast<float>(frame.y);
        c.frame_info[2] = 1.0f / static_cast<float>(frame.height);
        c.frame_info[3] = static_cast<float>(frame.width);
        c.ambient[0] = params.ambient.x;
        c.ambient[1] = params.ambient.y;
        c.ambient[2] = params.ambient.z;
        put_lights(c, params, shadows);
        const Vec2 sd = shine_direction(params.shine.angle_deg);
        c.shine_dir[0] = sd.x;
        c.shine_dir[1] = sd.y;
        c.shine_center = params.shine_center;
        c.shine_width = params.shine.width;
        c.shine_color[0] = params.shine.color.x;
        c.shine_color[1] = params.shine.color.y;
        c.shine_color[2] = params.shine.color.z;
        c.shine_softness = params.shine.softness;
        c.shine_strength = params.shine.strength;
        c.shine_mask = params.shine.slot_mask;
        for (size_t k = 0; k < params.patterns.size(); ++k) {
            const SurfacePattern& pat = params.patterns[k];
            GpuPattern& g = c.patterns[k];
            g.type = static_cast<std::uint32_t>(pat.type);
            g.mask = pat.slot_mask;
            g.strength = std::clamp(pat.strength, 0.0f, 1.0f);
            g.scale = std::isfinite(pat.scale) ? std::max(pat.scale, 0.1f) : 1.0f;
            g.color[0] = pat.color.x;
            g.color[1] = pat.color.y;
            g.color[2] = pat.color.z;
            g.angle = std::isfinite(pat.angle_deg) ? pat.angle_deg : 0.0f;
        }
        {
            ColorGradient grad = params.gradient;
            sort_gradient_stops(grad);
            c.grad_count = grad.enabled ? static_cast<std::uint32_t>(grad.count) : 0u;
            for (int k = 0; k < grad.count; ++k) {
                const GradientStop& st = grad.stops[static_cast<std::size_t>(k)];
                c.grad_stops[k][0] = st.color.x;
                c.grad_stops[k][1] = st.color.y;
                c.grad_stops[k][2] = st.color.z;
                c.grad_stops[k][3] = st.position;
            }
            const Vec2 dir = gradient_direction(grad.angle_deg);
            c.grad_dir[0] = dir.x;
            c.grad_dir[1] = dir.y;
            GradientSet set;
            set.text = grad;
            set.borders = params.border_gradients;
            c.grad_mask = text_gradient_mask(set);  // 自分のグラデーションを持つ縁取りの面は除く
            c.grad_whole[0] = params.gradient_lo.x;
            c.grad_whole[1] = params.gradient_lo.y;
            c.grad_whole[2] = params.gradient_hi.x;
            c.grad_whole[3] = params.gradient_hi.y;
            c.grad_blend = grad.blend == GradientBlend::Replace ? 1u : 0u;
            c.grad_range = grad.range == GradientRange::PerGlyph ? 1u : 0u;
            for (int l = 0; l < kEffectBorderLayers; ++l) {
                const auto li = static_cast<std::size_t>(l);
                ColorGradient bg = params.border_gradients[li];
                sort_gradient_stops(bg);
                const bool on = bg.enabled && bg.count > 0;
                c.bgrad_info[l][0] = on ? static_cast<std::uint32_t>(bg.count) : 0u;
                c.bgrad_info[l][1] = bg.slot_mask;
                c.bgrad_info[l][2] = bg.blend == GradientBlend::Replace ? 1u : 0u;
                const float glow = std::isfinite(params.border_glow[li]) ? std::max(params.border_glow[li], 0.0f) : 0.0f;
                std::memcpy(&c.bgrad_info[l][3], &glow, sizeof(float));
                for (int k = 0; k < bg.count; ++k) {
                    const GradientStop& st = bg.stops[static_cast<std::size_t>(k)];
                    c.bgrad_stops[l][k][0] = st.color.x;
                    c.bgrad_stops[l][k][1] = st.color.y;
                    c.bgrad_stops[l][k][2] = st.color.z;
                    c.bgrad_stops[l][k][3] = st.position;
                }
                const Vec2 bd = gradient_direction(bg.angle_deg);
                c.bgrad_dir[l][0] = bd.x;
                c.bgrad_dir[l][1] = bd.y;
                c.bgrad_box[l][0] = params.border_gradient_lo[li].x;
                c.bgrad_box[l][1] = params.border_gradient_lo[li].y;
                c.bgrad_box[l][2] = params.border_gradient_hi[li].x;
                c.bgrad_box[l][3] = params.border_gradient_hi[li].y;
            }
            // 文字ごとの質感
            for (int k = 0; k < kMaxLetterMaterials; ++k) {
                const LetterMaterial& lm = params.letter_materials[static_cast<std::size_t>(k)];
                c.letter_mats[k * 4 + 0] = to_gpu(lm.materials.front);
                c.letter_mats[k * 4 + 1] = to_gpu(lm.materials.bevel);
                c.letter_mats[k * 4 + 2] = to_gpu(lm.materials.side);
                c.letter_mats[k * 4 + 3] = to_gpu(lm.materials.back);
                if (lm.gradient) c.letter_flags[0] |= 1u << k;
            }
            const std::size_t nl = std::min(params.letter_ids.size(), kMaxLetterMaterialLetters);
            for (std::size_t i = 0; i < nl; ++i) {
                const std::uint32_t id = std::min<std::uint32_t>(params.letter_ids[i], kMaxLetterMaterials);
                c.letter_ids[i / 8] |= id << ((i % 8) * 4);
            }
        }
        {
            const IridescenceParams& ip = params.iridescence;
            c.iri_strength = std::isfinite(ip.strength) ? std::clamp(ip.strength, 0.0f, 1.0f) : 0.0f;
            c.iri_thickness = std::isfinite(ip.thickness) ? std::max(ip.thickness, 0.0f) : 400.0f;
            c.iri_variation = std::isfinite(ip.variation) ? std::clamp(ip.variation, 0.0f, 1.0f) : 0.0f;
            c.iri_scale = std::isfinite(ip.scale) ? std::max(ip.scale, 1.0f) : 60.0f;
            c.iri_mask = ip.slot_mask;
            const TextGlowParams& gp = params.text_glow;
            c.glow_strength = std::isfinite(gp.strength) ? std::clamp(gp.strength, 0.0f, 100.0f) : 0.0f;
            c.glow_color[0] = gp.color.x;
            c.glow_color[1] = gp.color.y;
            c.glow_color[2] = gp.color.z;
            c.glow_mask = gp.slot_mask;
            c.glow_mode = gp.mode == TextGlowColor::Surface ? 1u : 0u;
            for (int l = 0; l <= kEffectBorderLayers; ++l) {
                const SideGrooveParams& sg = params.side_grooves[static_cast<std::size_t>(l)];
                const SideGrooveInlay& inlay = params.groove_inlays[static_cast<std::size_t>(l)];
                c.groove_info[l][0] = static_cast<std::uint32_t>(std::clamp(sg.count, 0, kMaxSideGrooves));
                c.groove_info[l][1] = sg.slot_mask;
                c.groove_info[l][2] = sg.cut ? 1u : 0u;
                c.groove_info[l][3] = inlay.from_inner ? 1u : 0u;
                c.groove_shape[l][0] = std::isfinite(sg.width) ? std::max(sg.width, 0.0f) : 0.0f;
                c.groove_shape[l][1] = std::isfinite(sg.depth) ? std::max(sg.depth, 0.0f) : 0.0f;
                c.groove_shape[l][2] = std::isfinite(sg.darkness) ? std::clamp(sg.darkness, 0.0f, 1.0f) : 0.0f;
                c.groove_mats[l] = to_gpu(inlay.material);
                c.groove_range[l][0] = params.side_z[static_cast<std::size_t>(l)].x;
                c.groove_range[l][1] = params.side_z[static_cast<std::size_t>(l)].y;
            }
        }
    }
    auto plain_base = std::make_unique<SceneConstants>(*text_base);
    {
        SceneConstants& c = *plain_base;
        // 文字ではないもの (基本図形): 文字の質感の効果 (シャイン・模様・グラデ・虹色・発光・溝・文字ごとの質感) を当てない
        c.shine_strength = 0.0f;
        for (GpuPattern& pt : c.patterns) pt.type = 0u;
        c.grad_count = 0u;
        for (auto& bi : c.bgrad_info) bi[0] = 0u;
        for (std::uint32_t& ids : c.letter_ids) ids = 0u;
        c.iri_strength = 0.0f;
        c.glow_strength = 0.0f;
        for (auto& gi : c.groove_info) gi[0] = 0u;
    }
    auto item_c = std::make_unique<SceneConstants>();
    const bool crystals = traces_crystals(params) && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; });
    for (ID3D11Buffer* scene : {crystals ? crystal_scene_cb_.Get() : nullptr, reflections ? reflect_scene_cb_.Get() : nullptr}) {
        D3D11_MAPPED_SUBRESOURCE cm{};
        if (scene && SUCCEEDED(ctx->Map(scene, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
            std::memcpy(cm.pData, text_base.get(), sizeof(SceneConstants));
            ctx->Unmap(scene, 0);
        }
    }
    // 物 1 つの写る所の、中を通る光を求める (描いている途中の絵と深度の写しを取ってから)。その後は、物を描く状態に戻す
    const auto copy_with_depth = [&] {
        if (!copies.needs_copy({{-1.0f, -1.0f}, {1.0f, 1.0f}})) return;
        copy_scene(ctx, report);
        ctx->CopyResource(crystal_depth_.Get(), depth_.Get());
    };
    const auto back_to_scene = [&] {
        ID3D11RenderTargetView* rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->OMSetRenderTargets(1, &rtv, dsv_.Get());
        ctx->RSSetViewports(1, &vp);
        bind_scene();
        scene_shader = scene_ps_.Get();
    };
    if (crystals && !caustics_tried_ && shadows && !params.caustics.empty()) {
        // クリスタルを通ったライトの光 (M2-37)
        caustics_tried_ = true;
        const std::span<const std::byte> all = std::as_bytes(std::span(text_base.get(), 1));
        constexpr std::size_t from = offsetof(SceneConstants, grad_stops), to = offsetof(SceneConstants, deforms);
        draw_caustics(ctx, items, buffers, plans, params, all.subspan(from, to - from), report);
        back_to_scene();
    }
    const auto trace = [&](std::size_t index, const MeshBuffer& mesh) {
        copy_with_depth();
        trace_crystal(ctx, index, items[index], params, report);
        back_to_scene();
        bind_mesh(ctx, mesh);
    };
    // 環境を背景に (M2-20)。描いてある絵の下に敷く: 影だけの床は後ろの物を隠してαだけを残すので、先に描くと背景まで消える。
    // 屈折 (後ろの絵の写しを読む) があれば、その最初の物の前に敷く。物の順は不透明 → 透けて見える物なので、影だけの床はその前に済んでいる
    // レイトレーシングは、光を集めた後に敷く (draw_view)
    // 何も無い所の霧 (M2-54) は、環境より手前なので先に敷く
    BackgroundConstants backdrop;
    const bool sky_behind = !ray_ && background_constants(params, backdrop), fog_behind = !ray_ && fog_ready_ && params.fog.backdrop;
    bool backdrop_left = sky_behind || fog_behind;
    const auto lay_backdrop = [&] {
        if (fog_behind) draw_fog_backdrop(ctx);
        if (sky_behind) draw_background(ctx, backdrop);
        backdrop_left = false;
    };

    // 物 1 つの値 (行列・質感など) を書く
    const auto put_item = [&](std::size_t item_index) {
        const DrawItem& item = items[item_index];
        const ItemPlan& plan = plans[item_index];
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        SceneConstants& c = *item_c;
        c = item.text_effects ? *text_base : *plain_base;
        copy_matrix(c.world_view_proj, params.view_proj * item.world);
        copy_matrix(c.world, item.world);
        // 影だけのものはいつも影を受ける
        c.item_flags = (item.receive_shadows || item.shadow_only ? 1u : 0u) | (item.shadow_only ? 2u : 0u);
        if (lens_) {
            const auto [first, count] = lens_slabs_of(*lens_, params, item);
            c.item_flags |= 4u | (first << 8) | (count << 16);
            instances_ = count;
        }
        // 写し (散布 M2-49)。混ぜて重ねる物は奥から、ほかは手前から (隠れる画素を塗らずに済むように。M2-52)。
        // レイトレースで混ぜる物は、写しの番号でくじを引く (scene.hlsl)。番号がずれると、カメラを動かしたときに粒がちらつくので全部描く
        const bool blends = item.blend || std::any_of(plan.segments.begin(), plan.segments.end(), [](const DrawSegment& s) { return s.state.pass == DrawPass::Blend; });
        const CopyOrder order = !blends ? CopyOrder::FrontToBack : ray_ ? CopyOrder::All : CopyOrder::BackToFront;
        c.copy_count = bind_copies(ctx, item, params.view_proj * item.world, order, lens_ ? lens_->margin : Vec2{}, true);
        put_deforms(item, c.deforms, c.deform_count, c.deform_eps);
        put_deform_space(item, c.deform_space, c.deform_in_group);
        c.proj_inv_planar = item.projection.inv_planar;
        c.proj_inv_box = item.projection.inv_box;
        c.proj_center[0] = item.projection.center.x;
        c.proj_center[1] = item.projection.center.y;
        c.proj_center[2] = item.projection.center.z;
        c.env_pad[0] = static_cast<std::uint32_t>(item_index);  // 半透明のくじを物ごとに変える (raytrace の版だけが読む)
        const MeshMaterials& item_materials = item.materials ? *item.materials : params.materials;
        for (int layer = 0; layer <= kMaxBorderLayers; ++layer) {
            const FaceMaterials& fm =
                layer == 0 ? item_materials.text : item_materials.borders[static_cast<size_t>(layer - 1)];
            c.materials[layer * 4 + 0] = to_gpu(fm.front);
            c.materials[layer * 4 + 1] = to_gpu(fm.bevel);
            c.materials[layer * 4 + 2] = to_gpu(fm.side);
            c.materials[layer * 4 + 3] = to_gpu(fm.back);
        }
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(scene_cb_.Get(), 0);
        if (plan.styled || plan.reflect || ray_) {
            StylesConstants st{};
            put_styles(st.styles, item_materials.text);
            for (std::size_t l = 0; l < item_materials.borders.size(); ++l) put_styles(st.styles + (l + 1) * 4, item_materials.borders[l]);
            for (std::size_t l = 0; l < std::size(st.groove_styles); ++l) st.groove_styles[l] = to_gpu_style(params.groove_inlays[l].material);
            for (std::size_t k = 0; k < params.letter_materials.size(); ++k) {
                put_styles(st.letter_styles + k * 4, params.letter_materials[k].materials);
            }
            if (SUCCEEDED(ctx->Map(styles_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &st, sizeof(st));
                ctx->Unmap(styles_cb_.Get(), 0);
            }
        }
        return true;
    };
    // 物の範囲のうち、混ぜずに描くもの (後ろの絵も読まない) か。映り込みがあるときは、これを全部描いてから、映り込み、残りの順に描く
    enum class Part { All, Solid, Rest };
    const auto solid = [&](const DrawItem& item, const ItemPlan& plan, const DrawSegment& seg) {
        return !item.blend && seg.state.pass != DrawPass::Blend && !(plan.refract && seg.state.refract);
    };
    const auto range_material = [&](const DrawItem& item, const DrawSegment& seg) -> const PbrMaterial* {
        const bool own = seg.material != kSlotMaterial && item.range_materials && seg.material < item.range_materials->size();
        return own ? &(*item.range_materials)[seg.material] : nullptr;
    };
    const auto translucent_letters = [&](std::size_t i) { return !buffers[i]->ib && items[i].translucent && !items[i].translucent->empty(); };
    // 映り込む面を書いて、光線で調べる (M2-39)。Solid は不透明な物の全部、Rest は物 1 つ (only) の残り
    const auto reflect = [&](Part part, std::size_t only) {
        copy_with_depth();
        ID3D11ShaderResourceView* none[kReflectSrvs] = {};
        ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, none);
        ID3D11RenderTargetView* rtvs[2] = {reflect_position_.rtv.Get(), reflect_normals_.rtv.Get()};
        ctx->ClearRenderTargetView(rtvs[0], clear);
        ctx->ClearDepthStencilView(reflect_dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->OMSetRenderTargets(2, rtvs, reflect_dsv_.Get());
        const D3D11_VIEWPORT out_vp{0.0f, 0.0f, static_cast<float>(reflect_position_.width), static_cast<float>(reflect_position_.height), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &out_vp);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        ctx->PSSetShader(reflect_surface_ps_.Get(), nullptr, 0);
        ScreenRect area{{1.0f, 1.0f}, {-1.0f, -1.0f}};
        for (std::size_t i = part == Part::Rest ? only : 0; i < (part == Part::Rest ? only + 1 : items.size()); ++i) {
            const DrawItem& item = items[i];
            const ItemPlan& plan = plans[i];
            if (!buffers[i] || !plan.reflect || !put_item(i)) continue;
            const MeshBuffer& mb = *buffers[i];
            bind_mesh(ctx, mb);
            const auto textures = [&](std::uint32_t set) {
                if (!bind_textures(ctx, set, params)) bind_no_textures(ctx);
            };
            bool any = false;
            for (const DrawSegment& seg : plan.segments) {
                if (solid(item, plan, seg) != (part == Part::Solid)) continue;
                set_range(range_material(item, seg), plan.refract && seg.state.refract);
                ctx->RSSetState(seg.state.cull || seg.state.front_first ? rs_default : rs_nocull);
                textures(seg.state.textures);
                draw_segment(ctx, mb, seg);
                any = true;
            }
            if (part == Part::Rest && translucent_letters(i)) {
                set_range(nullptr, plan.refract);
                if (plan.letters_by_slot) ctx->IASetIndexBuffer(mb.letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                for (std::size_t k = 0; k < item.translucent->size(); ++k) {
                    const TranslucentRange& r = (*item.translucent)[k];
                    if (r.count == 0 || r.first + r.count > mb.count) continue;
                    if (plan.letters_by_slot) {
                        for_letter_groups(mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                            ctx->RSSetState(state.cull ? rs_default : rs_nocull);
                            textures(state.textures);
                            draw(ctx, n, first, true);
                        });
                    } else {
                        ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
                        textures(0);
                        draw(ctx, r.count, r.first, false);
                    }
                }
                any = true;
            }
            if (!any) continue;
            const ScreenRect r = item_rect(params, item.bounds, 0.0f);
            area.lo = {std::min(area.lo.x, r.lo.x), std::min(area.lo.y, r.lo.y)};
            area.hi = {std::max(area.hi.x, r.hi.x), std::max(area.hi.y, r.hi.y)};
        }
        set_range(nullptr, false);
        trace_reflection(ctx, area, params, report);
        back_to_scene();
    };
    // 不透明な面のうち、ほかの物が映っている画素だけを、その色を足して描き直す
    const auto redraw = [&] {
        reflecting_ = true;
        ctx->OMSetDepthStencilState(ds_equal_.Get(), 0);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ItemPlan& plan = plans[i];
            if (!buffers[i] || !plan.reflect || !std::any_of(plan.segments.begin(), plan.segments.end(), [&](const DrawSegment& s) { return solid(items[i], plan, s); }) ||
                !put_item(i)) {
                continue;
            }
            bind_mesh(ctx, *buffers[i]);
            for (const DrawSegment& seg : plan.segments) {
                if (!solid(items[i], plan, seg)) continue;
                set_range(range_material(items[i], seg), false, 2);
                ctx->RSSetState(seg.state.cull ? rs_default : rs_nocull);
                set_shader(color_shader(ctx, true, seg.state.textures, params));
                draw_segment(ctx, *buffers[i], seg);
            }
        }
        reflecting_ = false;
        set_range(nullptr, false);
        set_shader(scene_ps_.Get());
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        copies.drawn({{-1.0f, -1.0f}, {1.0f, 1.0f}});
    };

    const auto draw_item = [&](std::size_t item_index, Part part) {
        const DrawItem& item = items[item_index];
        const MeshBuffer* mb = buffers[item_index];
        if (!mb) return;
        const ItemPlan& plan = plans[item_index];
        const bool letters_left = part != Part::Solid && translucent_letters(item_index);
        if (part != Part::All && !letters_left &&
            std::none_of(plan.segments.begin(), plan.segments.end(), [&](const DrawSegment& s) { return solid(item, plan, s) == (part == Part::Solid); })) {
            return;
        }
        if (backdrop_left && plan.refract && part != Part::Solid) {
            lay_backdrop();
            bind_scene();
        }
        // 透ける物の映り込みは、ここまでに描いた絵を使って 1 つずつ調べる
        const bool reflected = part == Part::Rest && plan.reflect;
        if (reflected) reflect(Part::Rest, item_index);
        if (!put_item(item_index)) return;
        reflecting_ = reflected;

        // 半透明の範囲は 3 頂点ずつの並びのときだけ (番号で描く形は持たない)
        const bool has_translucent = letters_left;
        // 質感ごとの範囲 (M1-2): 不透明 → 半透明の順。描き方がみな同じなら今までどおり全体を 1 回
        bind_mesh(ctx, *mb);
        bool traced = false;  // この物の中を通る光を求めたか (M2-35)
        for (const DrawSegment& seg : plan.segments) {
            if (part != Part::All && solid(item, plan, seg) != (part == Part::Solid)) continue;
            const PbrMaterial* own = range_material(item, seg);
            const bool refract = plan.refract && seg.state.refract;
            if (refract && crystals) {
                if (!traced) trace(item_index, *mb);
                traced = true;
            } else if (refract && copies.needs_copy(item_rect(params, item.bounds, plan.refract_reach))) {
                copy_scene(ctx, report);
            }
            set_range(own, refract, reflected ? 1u : 0u);
            // 屈折は混ぜた結果をシェーダが出す。レイトレーシングは、不透明度のくじに当たった回だけ描く
            const bool blend = !ray_ && !refract && (item.blend || seg.state.pass == DrawPass::Blend);
            const bool front_then_back = blend && seg.state.front_first && params.culling;
            ctx->RSSetState(seg.state.cull || front_then_back ? rs_default : rs_nocull);
            ctx->OMSetBlendState(blend ? blend_premultiplied_.Get() : nullptr, nullptr, 0xffffffff);
            if (ray_) {
                if (!bind_textures(ctx, seg.state.textures, params)) bind_no_textures(ctx);
            } else if (params.view_mode == 0) {
                const bool style = own ? styled(*own) && !item.shadow_only : plan.styled;
                set_shader(color_shader(ctx, style, seg.state.textures, params));
            }
            draw_segment(ctx, *mb, seg);
            report.triangles += seg.count / 3 * std::size_t{copies_};
            if (front_then_back) {
                if (reflected) set_range(own, refract);  // 調べたのは手前の面だけ
                ctx->RSSetState(rs_back_.Get());
                draw_segment(ctx, *mb, seg);
                report.triangles += seg.count / 3 * std::size_t{copies_};
            }
            // 同じ物の屈折の範囲どうし (ガラスの前面と側面など) は、描く前の写しを共に読む
            if (refraction && !refract) copies.drawn(item_rect(params, item.bounds, 0.0f));
        }
        if (plan.refract || part != Part::All) copies.drawn(item_rect(params, item.bounds, 0.0f));
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        set_range(nullptr, plan.refract && has_translucent, reflected && has_translucent ? 1u : 0u);
        if (!ray_) set_shader(scene_ps_.Get());
        if (has_translucent && ray_) {
            // 半透明の文字も、文字ごとのくじに当たった回だけ描く (奥から並べなくてよい)
            if (plan.letters_by_slot) {
                ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                    for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                        ctx->RSSetState(state.cull ? rs_default : rs_nocull);
                        if (!bind_textures(ctx, state.textures, params)) bind_no_textures(ctx);
                        draw(ctx, n, first, true);
                    });
                }
            } else {
                ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
                bind_no_textures(ctx);
                draw(ctx, mb->count - plan.limit, plan.limit, false);
            }
            report.triangles += (mb->count - plan.limit) / 3 * std::size_t{copies_};
        } else if (has_translucent) {
            if (plan.refract && crystals && !traced) trace(item_index, *mb);
            ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
            report.triangles += draw_translucent(ctx, item, *mb, plan, params, copies, report);
            if (refraction || part != Part::All) copies.drawn(item_rect(params, item.bounds, 0.0f));
            set_range(nullptr, false);
        }
        reflecting_ = false;
        ctx->RSSetState(rs_default);
    };
    // 煙・雲 (M2-55) と浮遊物 (M2-56)。透ける物の間に、奥から順に重ねる。すき間の陰りは、煙・雲・浮遊物を暗くしないように、
    // 最初の 1 つの前に済ませる (それより手前の透ける物には掛からない)。レイトレーシングは、光を集めた後に重ねる (draw_view)
    ao_done_ = false;
    std::size_t next_air = ray_ ? params.airs.size() : 0;
    const auto draw_airs = [&](std::size_t item_index) {
        bool any = false;
        for (; next_air < params.airs.size() && params.airs[next_air].before <= item_index; ++next_air) {
            const AirPass& air = params.airs[next_air];
            if (!draws_air(air)) continue;
            if (!ao_done_) run_ao(ctx, params, msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get(), report);
            ao_done_ = any = true;
            draw_air(ctx, params, air);
        }
        if (!any) return;
        copies.drawn({{-1.0f, -1.0f}, {1.0f, 1.0f}});
        back_to_scene();
    };
    if (reflections) {
        for (std::size_t i = 0; i < items.size(); ++i) draw_item(i, Part::Solid);
        const auto shiny_solid = [&](const std::size_t i) {
            return buffers[i] && plans[i].reflect && std::any_of(plans[i].segments.begin(), plans[i].segments.end(), [&](const DrawSegment& s) { return solid(items[i], plans[i], s); });
        };
        bool any = false;
        for (std::size_t i = 0; i < items.size() && !any; ++i) any = shiny_solid(i);
        if (any) {
            reflect(Part::Solid, 0);
            redraw();
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            draw_airs(i);
            draw_item(i, Part::Rest);
        }
        ID3D11ShaderResourceView* none[kReflectSrvs] = {};
        ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, none);
    } else {
        for (std::size_t i = 0; i < items.size(); ++i) {
            draw_airs(i);
            draw_item(i, Part::All);
        }
    }
    draw_airs(std::numeric_limits<std::size_t>::max());
    instances_ = copies_ = 1;
    if (backdrop_left) lay_backdrop();

    // 影のスライスを外す (次のフレームで書き込むため)。質感の画像も外す (使わなくなったら捨てられるように)
    if (bound_textures_ != 0) {
        ID3D11ShaderResourceView* none[kTexSlots] = {};
        ctx->PSSetShaderResources(kTexSrvFirst, kTexSlots, none);
        bound_textures_ = 0;
    }
    {
        ID3D11ShaderResourceView* none[3] = {nullptr, nullptr, nullptr};  // 屈折用の写し・鏡の環境も
        ctx->PSSetShaderResources(1, 3, none);
        ctx->PSSetShaderResources(kProfileSrv, 1, none);
        ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, none);
    }
    unbind_fog(ctx);
    if (ray_) {
        // 光を集めるシェーダは、文字の質感の効果も入った値を読む (物ごとに当てるかは RayInstance::flags)
        RayScene::unbind(ctx);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, text_base.get(), sizeof(SceneConstants));
            ctx->Unmap(scene_cb_.Get(), 0);
        }
    }
}

}  // namespace text3d::win
