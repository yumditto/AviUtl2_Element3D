// 視点: 3D の絵・選択の枠・ライトとカメラの印・ドラッグで落とす所・マウスの操作 (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#include "scene3d/light.hpp"
#include "scene3d/material_edit.hpp"
#include "common.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::plugin::editor {

namespace {

constexpr int kMaxViewportSize = 4096;

// 描く絵の大きさ (とても大きな窓では、縦横比を保って縮める)
double view_picture_scale() {
    const PixelRect& c = g.view_frame.canvas;
    return std::min(1.0, static_cast<double>(kMaxViewportSize) / static_cast<double>(std::max({c.width, c.height, 1})));
}

int view_picture_side(int canvas) { return std::max(static_cast<int>(canvas * view_picture_scale()), 1); }

bool ensure_view_texture() {
    const int w = view_picture_side(g.view_frame.canvas.width), h = view_picture_side(g.view_frame.canvas.height);
    if (g.view_tex && g.view_w == w && g.view_h == h) return true;
    g.view_srv.Reset();
    g.view_tex = make_view_texture(w, h);
    if (!g.view_tex) return false;
    if (FAILED(g.device->CreateShaderResourceView(g.view_tex.Get(), nullptr, &g.view_srv))) {
        g.view_tex.Reset();
        return false;
    }
    if (!g.view_blend) {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA,
                              D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        g.device->CreateBlendState(&bd, &g.view_blend);
    }
    g.view_w = w;
    g.view_h = h;
    g.view_dirty = true;
    return true;
}

}  // namespace

ComPtr<ID3D11Texture2D> make_view_texture(int width, int height) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    g.device->CreateTexture2D(&td, nullptr, &texture);
    return texture;
}

ViewRender view_render(const Scene& shown, const Camera& camera, bool moving, PictureSize size) {
    ViewRender r;
    SceneRenderInput& in = r.in;
    in.scene = &shown;
    in.owner = &g;
    in.quality = shown.render.preview;
    in.quality.ssaa = 1;  // エディタは表示の大きさで描くので、高品質の縮小はしない
    in.quality.ray_passes = 0;  // レイトレーシングは出力だけ (M2-34)
    // 何十回も描く被写界深度の「高品質」は、止まってから描く。動かしている間は「標準」
    r.light = moving && in.quality.dof == DofQuality::High;
    if (r.light) in.quality.dof = DofQuality::Standard;
    in.moving = moving;
    in.wait_shaders = false;
    in.camera = &camera;
    in.uv_checker = g.uv_checker;
    const bool half = size == PictureSize::Half;
    r.width = view_picture_side(g.view_frame.canvas.width);
    r.height = view_picture_side(g.view_frame.canvas.height);
    if (half) {
        r.width = half_of(r.width);
        r.height = half_of(r.height);
    }
    // 枠の中は、枠の大きさだけで描いたのと同じ絵にする (M2-66)。枠を出しているときは、光のにじみを枠の外から受け取らない
    const PixelRect f = g.view_frame.frame_in_canvas();
    const auto at = [k = view_picture_scale() * (half ? 0.5 : 1.0)](int v) { return static_cast<int>(v * k); };
    in.frame = {at(f.x), at(f.y), std::max(at(f.width), 1), std::max(at(f.height), 1), g.frame_shown};
    in.guard = text3d::win::StateGuard::Manual;  // 自前のデバイスなので軽い方で
    in.shape_of = worker_shape;
    return r;
}

// moving: 値・視点・時間を動かしている途中か、再生中
void render_view(bool moving, bool play_only) {
    if (!g.view_tex || !g.has_doc || (!g.view_dirty && (moving || !g.view_light))) return;
    g.view_dirty = false;
    const auto t0 = std::chrono::steady_clock::now();
    const Camera view = view_cam_in(g.shown);
    const ViewRender r = view_render(g.shown, view, moving);
    g.view_light = r.light;
    const auto spent = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    // 前の周で残したコマがあれば、描かずに出す (M2-76)
    if (begin_play_picture(r, play_only)) {
        g.view_light = true;
        if (!g.picked.empty()) follow_play_shapes(false);  // 選択の枠とギズモの大きさのため
        g.view_ms = spent();
        return;
    }
    if (g.playing) follow_play_shapes(play_only);  // 再生しながら視点を動かしている間は、待たずに頼むだけ
    const bool shapes_ready = play_only && play_shapes_ready();
    SceneRenderReport report;
    const bool drawn = g.renderer.render(g.view_tex.Get(), r.in, report);
    keep_play_picture(report, drawn, shapes_ready);
    set_trouble(Trouble::Render, drawn ? std::wstring() : L"描画に失敗: " + report.render.error);
    // クリスタル・映り込み・霧・煙も、動かしている間は軽く描く
    if (moving && (report.render.crystals > 0 || report.render.reflections > 0 || report.render.fog_cells > 0 || report.render.volumes > 0)) {
        g.view_light = true;
    }
    g.crystal_pending = report.render.crystal_pending;
    g.reflection_pending = report.render.reflection_pending;
    g.fog_pending = report.render.fog_pending;
    g.volume_pending = report.render.volume_pending;
    g.motes_pending = report.render.motes_pending;
    if (const int width = static_cast<int>(report.render.backdrop_width); width != g.backdrop_width) {
        g.backdrop_width = width;
        g.extra_frames = std::max(g.extra_frames, 2);  // 右の設定の知らせ (draw_backdrop_note) を出し直す
    }
    // 読めない質感の画像は、直るまで知らせる (詳しくは右の設定のスロット)
    const std::wstring bad = report.texture_error_text(g.shown);
    set_trouble(Trouble::Textures, bad.empty() ? bad : L"質感の画像を読めません: " + bad);
    const std::string fonts = missing_fonts(scene_text_fonts(g.scene));  // 文字列のキーで後から出る分も
    set_trouble(Trouble::Fonts, fonts.empty() ? std::wstring() : L"フォントがありません (代わりのフォントで描きます): " + from_utf8(fonts));
    g.view_ms = spent();
}

//---------------------------------------------------------------------
//	画面: 中 (視点)
//---------------------------------------------------------------------
// 視点のカメラ (size: 描く絵 = g.view_frame.canvas の大きさ。物の大きさは出力の枠の高さで決まる。render_view と同じ写り方)
FrameCamera view_camera(ImVec2 size) { return view_camera(view_cam_in(g.shown), size); }
FrameCamera view_camera(const Camera& camera, ImVec2 size) {
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    return make_frame_camera(&camera, size.x, size.y, scene_h, static_cast<float>(g.view_frame.frame.height) / scene_h);
}

std::optional<SurfaceHit> surface_at(const FrameCamera& camera, float x, float y, ImVec2 size) {
    if (!g.worker) return std::nullopt;
    std::vector<std::shared_ptr<const BuiltShape>> keep;  // 調べ終わるまで形を持っておく
    return pick_surface(g.shown, camera, size.x, size.y, x, y, [&](const Object& o) -> const text3d::TextMesh* {
        std::shared_ptr<const BuiltShape> shape = g.worker->shape(o.id);
        if (!shape || !shape->mesh) return nullptr;
        keep.push_back(shape);
        return shape->mesh.get();
    }, worker_shape);
}

namespace {

// 視点のライト・カメラの印 (形の無いライト・カメラを視点で見て選ぶため。S4-5・M2-1)
struct LightMark {
    std::string id;
    LightType type = LightType::Point;
    ImVec2 at;                  // 印の場所 (視点の左上から px)
    bool aim = false;           // 照らす向きの線を出す
    ImVec2 aim_to;              // 向きの線の先
    std::vector<ImVec2> outline;  // エリアの面の縁 (閉じた線)
    bool target = false;        // 注視点を向けている (M2-3。選んでいるときだけ注視点の印と線を出す)
    ImVec2 target_at;           // 注視点の場所
    bool camera = false;        // カメラ (M2-1。aim = 見ている向きの線)
    bool active = false;        // 描画カメラ (印を塗る)
    // カメラの枠 (12/22。エディットカメラで見ているとき): 注視点の面で写る範囲の 4 隅 (左上・右上・右下・左下)。
    // 印から 4 隅への線と四角で四角すいを描き、下の面を塗って上下を分かるようにする。隅が視点の後ろなら空
    std::vector<ImVec2> frame;
    std::vector<ImVec2> focus;  // 被写界深度が有効なとき: ピントが合う面の 4 隅 (選んでいるときだけ出す。M2-25b)
};

// 見えるライト・カメラの印 (視点の後ろのものは出さない。描画カメラで見ているとき、そのカメラは視点そのものなので出ない)
std::vector<LightMark> light_marks(ImVec2 size) {
    std::vector<LightMark> out;
    const FrameCamera cam = view_camera(size);
    const auto project = [&](Vec3 p, ImVec2& at) {
        const text3d::ScreenPoint sp = text3d::project_to_screen(cam.view_proj, p, size.x, size.y);
        at = ImVec2(sp.x, sp.y);
        return sp.visible;
    };
    const Object* active_cam = active_camera_object(g.shown);
    for (const Object& o : g.shown.objects) {
        if (o.type == ObjectType::Camera && is_visible(g.shown, o)) {
            if (viewing_render_camera() && &o == active_cam) continue;
            const Camera c = world_camera(g.shown, o);
            LightMark m;
            m.id = o.id;
            m.camera = true;
            m.active = &o == active_cam;
            if (!project(c.position, m.at)) continue;
            const Vec3 d = c.target - c.position;
            const float len = text3d::length(d);
            if (len > 1e-3f) {
                const float k = text3d::length(c.position - cam.eye) * ui::px(ui::kLightAim) / std::max(cam.focal_px, 1.0f);
                m.aim = project(c.position + d * (k / len), m.aim_to);
            }
            if (o.camera.aim) m.target = project(c.target, m.target_at);  // オフなら注視点の印は出さない
            if (!viewing_render_camera()) {
                const float aspect = static_cast<float>(std::max(g.shown.settings.width, 1)) /
                                     static_cast<float>(std::max(g.shown.settings.height, 1));
                for (const Vec3& p : camera_frame_corners(c, aspect)) {
                    ImVec2 at;
                    if (!project(p, at)) {
                        m.frame.clear();
                        break;
                    }
                    m.frame.push_back(at);
                }
                if (c.dof && len > 1e-3f) {
                    for (const Vec3& p : camera_frame_corners(c, aspect)) {
                        ImVec2 at;
                        if (!project(c.position + (p - c.position) * (c.focus_depth / len), at)) {
                            m.focus.clear();
                            break;
                        }
                        m.focus.push_back(at);
                    }
                }
            }
            out.push_back(std::move(m));
            continue;
        }
        if (o.type != ObjectType::Light || !is_shown(g.shown, o)) continue;
        const text3d::Mat4 w = world_matrix(g.shown, o);
        const Vec3 pos{w.m[0][3], w.m[1][3], w.m[2][3]};
        LightMark m;
        m.id = o.id;
        m.type = o.light.type;
        if (!project(pos, m.at)) continue;
        const auto axis = [&](int c) { return text3d::normalize(Vec3{w.m[0][c], w.m[1][c], w.m[2][c]}); };
        if (light_has_direction(o.light)) {
            // 画面でいつも同じくらいの長さに見えるよう、視点からの距離に合わせる
            const float k = text3d::length(pos - cam.eye) * ui::px(ui::kLightAim) / std::max(cam.focal_px, 1.0f);
            m.aim = project(pos + axis(2) * k, m.aim_to);
        }
        if (light_aims(o.light)) {
            const text3d::Mat4 pw = parent_world(g.shown, o);
            const text3d::Vec4 t = pw * text3d::Vec4{o.light.target.x, o.light.target.y, o.light.target.z, 1.0f};
            m.target = project(Vec3{t.x, t.y, t.z}, m.target_at);
        }
        if (m.type == LightType::Area) {
            const Vec3 r = axis(0) * (o.light.width * 0.5f);
            const bool disc = o.light.area_shape == AreaShape::Disc;
            const Vec3 u = axis(1) * ((disc ? o.light.width : o.light.height) * 0.5f);
            const int n = disc ? 32 : 4;
            for (int i = 0; i < n; ++i) {
                Vec3 p;
                if (disc) {
                    const float a = static_cast<float>(i) * 6.2831853f / static_cast<float>(n);
                    p = pos + r * std::cos(a) + u * std::sin(a);
                } else {
                    const float sx = (i == 0 || i == 3) ? -1.0f : 1.0f, sy = i < 2 ? -1.0f : 1.0f;
                    p = pos + r * sx + u * sy;
                }
                ImVec2 at;
                if (!project(p, at)) {
                    m.outline.clear();
                    break;
                }
                m.outline.push_back(at);
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}

// 点 (x, y) の近くのライトの印 (一番近いもの)。無ければ空
std::string pick_light_mark(float x, float y, ImVec2 size) {
    const float reach = ui::px(ui::kLightMark) * 1.5f;
    std::string best;
    float best_d = reach * reach;
    for (const LightMark& m : light_marks(size)) {
        const float dx = m.at.x - x, dy = m.at.y - y;
        const float d = dx * dx + dy * dy;
        if (d <= best_d) {
            best_d = d;
            best = m.id;
        }
    }
    return best;
}

void draw_light_marks(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    const float r = ui::px(ui::kLightMark), line = ui::px(ui::kLine);
    const auto at = [&](ImVec2 p) { return ImVec2(pos.x + p.x, pos.y + p.y); };
    for (const LightMark& m : light_marks(size)) {
        const ImU32 col = is_picked(m.id) ? ui::color::accent : ui::color::text;
        if (m.outline.size() >= 2) {
            for (std::size_t i = 0; i < m.outline.size(); ++i) {
                dl->AddLine(at(m.outline[i]), at(m.outline[(i + 1) % m.outline.size()]), col, line);
            }
        }
        if (m.frame.size() == 4) {
            // カメラの枠: 下の面 (印・右下・左下) を薄く塗り、印から 4 隅への線と注視点の面の四角
            dl->AddTriangleFilled(at(m.at), at(m.frame[2]), at(m.frame[3]),
                                  is_picked(m.id) ? ui::color::accent_veil : ui::color::camera_frame_fill);
            for (std::size_t i = 0; i < 4; ++i) {
                dl->AddLine(at(m.at), at(m.frame[i]), col, line);
                dl->AddLine(at(m.frame[i]), at(m.frame[(i + 1) % 4]), col, line);
            }
        }
        if (m.focus.size() == 4 && is_picked(m.id)) {
            for (std::size_t i = 0; i < 4; ++i) dl->AddLine(at(m.focus[i]), at(m.focus[(i + 1) % 4]), ui::color::text_weak, line);
        }
        if (m.aim && m.frame.empty()) dl->AddLine(at(m.at), at(m.aim_to), col, line);
        if (m.target && is_picked(m.id)) {
            // 注視点: 印から注視点への線と、注視点の十字
            const float c = ui::px(ui::kLightMark) * 0.6f;
            const ImVec2 t = at(m.target_at);
            dl->AddLine(at(m.at), t, ui::color::text_weak, line);
            dl->AddLine(ImVec2(t.x - c, t.y), ImVec2(t.x + c, t.y), col, line * 2.0f);
            dl->AddLine(ImVec2(t.x, t.y - c), ImVec2(t.x, t.y + c), col, line * 2.0f);
        }
        // 輪郭を背景の色で縁取って、明るい所でも見えるように
        if (m.camera) {
            ui::camera_glyph(dl, at(m.at), r + line, ui::color::bg, line * 3.0f, m.active);
            ui::camera_glyph(dl, at(m.at), r, col, line, m.active);
            continue;
        }
        ui::light_glyph(dl, at(m.at), r + line, ui::color::bg, line * 3.0f, m.type == LightType::Directional);
        ui::light_glyph(dl, at(m.at), r, col, line, m.type == LightType::Directional);
    }
}

// 視点の点 (視点の左上から px) に写っている、選ぶオブジェクト (グループの中身は一番外のグループ。deeper なら 1 つ中へ)。
// ライト・カメラは印の近く。何も無ければ空
std::string view_target_at(float x, float y, ImVec2 size, bool deeper) {
    // ライト・カメラの印を先に (形が無いので、印の近くをクリックして選ぶ)
    if (std::string light = pick_light_mark(x, y, size); !light.empty()) return light;
    if (!g.worker) return {};
    const FrameCamera camera = view_camera(size);
    const std::optional<SurfaceHit> hit = surface_at(camera, x, y, size);
    // 煙・雲 (M2-55): 後ろの物を半分より多く隠しているか、後ろに何も無ければ、そちらを選ぶ
    std::string id = pick_volume(g.shown, camera, size.x, size.y, x, y, hit ? hit->depth : std::numeric_limits<float>::infinity());
    if (id.empty() && hit) id = hit->id;
    if (id.empty()) id = pick_motes(g.shown, camera, size.x, size.y, x, y);  // 浮遊物 (M2-56) は、ほかに何も無い所の粒だけ
    if (id.empty()) return {};
    const std::string active = g.sel == Selection::Text ? std::string(kTextObjectId) : g.sel == Selection::Object ? g.sel_id : std::string();
    return click_target(g.shown, id, active, deeper);
}

}  // namespace

//---------------------------------------------------------------------
//	文字ごとのカーニング (M2-10)
//---------------------------------------------------------------------
// 選んでいる文字の外接直方体 (文字のオブジェクトの座標)。形がまだ無ければ nullopt
std::optional<text3d::Bounds> picked_letters_bounds(const Object& owner) {
    if (g.letters.empty() || !g.worker) return std::nullopt;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner.id);
    if (!shape || !shape->mesh) return std::nullopt;
    std::optional<text3d::Bounds> out;
    for (const int i : g.letters) {
        const std::optional<text3d::Bounds> b = letter_bounds(*shape->mesh, static_cast<std::size_t>(i));
        if (!b) continue;
        if (!out) {
            out = b;
            continue;
        }
        out->min = {std::min(out->min.x, b->min.x), std::min(out->min.y, b->min.y), std::min(out->min.z, b->min.z)};
        out->max = {std::max(out->max.x, b->max.x), std::max(out->max.y, b->max.y), std::max(out->max.z, b->max.z)};
    }
    return out;
}

namespace {

// Shift+クリック: 選んでいる文字のオブジェクトの文字の上なら、その文字を選ぶ・外す。文字の上でなければ false
bool toggle_letter_at(float x, float y, ImVec2 size) {
    const Object* owner = letter_owner();
    if (!owner || !g.worker || owner->solo_hidden) return false;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner->id);
    if (!shape || !shape->mesh) return false;
    const int i = pick_letter(g.shown, *owner, *shape->mesh, view_camera(size), size.x, size.y, x, y, worker_shape);
    if (i < 0) return false;
    sync_letters();
    const auto it = std::find(g.letters.begin(), g.letters.end(), i);
    if (it != g.letters.end()) {
        g.letters.erase(it);
    } else {
        g.letters.insert(std::upper_bound(g.letters.begin(), g.letters.end(), i), i);
    }
    g.view_dirty = true;
    return true;
}

void pick_in_view(float x, float y, ImVec2 size) {
    // 文字ごとのカーニング (M2-10): 選んでいる文字のオブジェクトの文字の上を Shift+クリックすると文字を選ぶ
    // 右の設定で「文字分解」を開いている間は、文字の代わりにパーツを選ぶ (M2-84)
    if (ImGui::GetIO().KeyShift && (picking_pieces() ? toggle_piece_at(x, y, size) : toggle_letter_at(x, y, size))) return;
    const bool had_pieces = clear_picked_pieces();
    const bool had_letters = !g.letters.empty() || had_pieces;
    g.letters.clear();
    // グループの中身は一番外のグループを選ぶ (ダブルクリックで 1 つ中へ)
    const bool deeper = ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] >= 2;
    const std::string id = view_target_at(x, y, size, deeper);
    if (!id.empty()) {
        click_select(id, false);
        // 文字のダブルクリック (M2-82): 右の設定の文字の欄へ
        if (const Object* o = find_object(g.eval, id); deeper && o && o->type == ObjectType::Text && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) {
            if (g.arrange.view_wide) toggle_wide_view();  // 右の設定を隠していた
            g.text_reveal = true;
            request_frame();
        }
    } else if (!had_letters && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) {
        deselect_objects();  // 選んでいた文字を外すクリックでは、オブジェクトは選んだまま
    }
}

// オブジェクトを囲む立体の枠 (形の外接直方体の 12 本の辺。グループは中身全体)
void draw_object_box(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, const Object& o, float width) {
    const Body body = body_of(g.shown, o, true, true);
    if (same_vec3(body.bounds.min, body.bounds.max)) return;
    const auto edges = bounds_edges(body.world, body.bounds, cam, size.x, size.y);
    for (const ScreenEdge& e : edges) {
        if (!e.visible) continue;
        dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent, width);
    }
}

// 外接直方体の枠 (太く)
void draw_bounds_box(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, const text3d::Mat4& world,
                     const text3d::Bounds& b) {
    for (const ScreenEdge& e : bounds_edges(world, b, cam, size.x, size.y)) {
        if (!e.visible) continue;
        dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent,
                    ui::px(ui::kLineBold));
    }
}

// 右の設定の一覧で選んだメッシュを囲む枠 (太く。M1-7)。変形は見ない (変形する前の形を囲む)
void draw_mesh_boxes(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam) {
    if (g.mesh_sel.empty() || g.sel != Selection::Object || g.sel_id != g.mesh_owner) return;
    const Object* o = find_object(g.shown, g.mesh_owner);
    if (!o || o->type != ObjectType::Model || !is_shown(g.shown, *o)) return;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(o->id);
    if (!shape || !shape->model || !shape->model->ok()) return;
    if (g.mesh_boxes_file.lock() != shape->model || g.mesh_boxes_sel != g.mesh_sel || g.mesh_boxes_fit != o->model.fit) {
        g.mesh_boxes_file = shape->model;
        g.mesh_boxes_sel = g.mesh_sel;
        g.mesh_boxes_fit = o->model.fit;
        std::vector<std::uint32_t> ids;
        for (std::size_t i = 0; i < shape->model->meshes.size(); ++i) {
            if (g.mesh_sel.count(shape->model->meshes[i])) ids.push_back(static_cast<std::uint32_t>(i));
        }
        g.mesh_boxes.clear();
        for (const std::optional<text3d::Bounds>& b : model_mesh_bounds(*shape->model, *o, ids)) {
            if (b) g.mesh_boxes.push_back(*b);
        }
    }
    const text3d::Mat4 world = world_matrix(g.shown, *o);
    for (const text3d::Bounds& b : g.mesh_boxes) {
        draw_bounds_box(dl, pos, size, cam, world, model_draw_bounds(*o, b));
    }
}

// 選んでいるオブジェクトを囲む立体の枠 (形の外接直方体の 12 本の辺)。最後に選んだものは太く
void draw_selection_box(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.worker) return;
    const std::vector<std::string> ids = picked_ids();
    if (ids.empty()) return;
    const FrameCamera cam = view_camera(size);
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    for (const std::string& id : ids) {
        const Object* o = find_object(g.shown, id);
        if (!o || !is_shown(g.shown, *o)) continue;
        draw_object_box(dl, pos, size, cam, *o, ui::px(id == ids.back() && ids.size() > 1 ? ui::kLineBold : ui::kLine));
    }
    draw_mesh_boxes(dl, pos, size, cam);
    draw_piece_lines(dl, pos, size);
    // 選んでいる文字 (M2-10): 文字ごとの枠 (太く)
    if (const Object* owner = letter_owner(); owner && !owner->solo_hidden && !g.letters.empty() && g.worker) {
        if (const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner->id); shape && shape->mesh) {
            const text3d::Mat4 world = world_matrix(g.shown, *owner);
            for (const int i : g.letters) {
                const std::optional<text3d::Bounds> b = letter_bounds(*shape->mesh, static_cast<std::size_t>(i));
                if (!b) continue;
                for (const ScreenEdge& e : bounds_edges(world, *b, cam, size.x, size.y)) {
                    if (!e.visible) continue;
                    dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent,
                                ui::px(ui::kLineBold));
                }
            }
        }
    }
    dl->PopClipRect();
}

// 視点へ質感を落とす (M1-3): 離した所の面の枠に割り当てる。Shift を押していればそのオブジェクトの全部の枠
// (選んでいる物の上なら、選んだもの全部)、Ctrl ならモデルのその場所のメッシュだけ (M1-7)。
// ドラッグ中は当たるオブジェクトを太い枠で囲み、運んでいる吹き出しにどこへ入るかを出す
void handle_material_drop(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering || !g.worker) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const FrameCamera cam = view_camera(size);
    const std::optional<SurfaceHit> hit = surface_at(cam, mouse.x - pos.x, mouse.y - pos.y, size);
    if (!hit) {
        g.drop_hint = "立体の上で離すと、その面に割り当てます";
        return;
    }
    const Object* o = find_object(g.shown, hit->id);
    if (!o) return;
    if (!accepts_materials(*o)) {
        g.drop_hint = "このオブジェクトには割り当てられません";
        return;
    }
    if (o->locked) {
        g.drop_hint = "ロックしているので変えられません";
        return;
    }
    // Ctrl: モデルのその場所のメッシュだけ (M1-7)
    if (ImGui::GetIO().KeyCtrl && o->type == ObjectType::Model) {
        const std::shared_ptr<const BuiltShape> shape = g.worker->shape(o->id);
        const std::shared_ptr<const ModelFile> file = shape && shape->model && shape->model->ok() ? shape->model : nullptr;
        const int mesh = file && file->meshes.size() >= 2 ? model_mesh_at(*file, *o, hit->triangle) : -1;
        if (mesh < 0) {
            g.drop_hint = "ここではメッシュを選べません (メッシュが 1 つか、くり抜き・合体で切れた面)";
            return;
        }
        const auto index = static_cast<std::uint32_t>(mesh);
        const text3d::Mat4 world = world_matrix(g.shown, *o);
        dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        for (const std::optional<text3d::Bounds>& b : model_mesh_bounds(*file, *o, std::span<const std::uint32_t>(&index, 1))) {
            if (b) draw_bounds_box(dl, pos, size, cam, world, model_draw_bounds(*o, *b));
        }
        dl->PopClipRect();
        const std::string& name = file->meshes[index];
        g.drop_hint = "メッシュ「" + name + "」に割り当て" + (drag->make ? " (新しい質感)" : "");
        if (peek.dropped) assign_meshes_later(o->id, {name}, *drag);
        return;
    }
    const bool all = ImGui::GetIO().KeyShift;
    // Shift: 選んでいる物の上なら、選んだもの全部 (グループなら中身も)
    if (all) {
        const std::vector<std::string> targets = material_targets(g.eval, picked_ids());
        if (targets.size() >= 2 && std::find(targets.begin(), targets.end(), o->id) != targets.end()) {
            dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
            for (const std::string& id : targets) {
                if (const Object* x = find_object(g.shown, id); x && is_shown(g.shown, *x)) {
                    draw_object_box(dl, pos, size, cam, *x, ui::px(ui::kLineBold));
                }
            }
            dl->PopClipRect();
            g.drop_hint = "選択中の " + std::to_string(targets.size()) + " 個の全部の面に割り当て" + (drag->make ? " (新しい質感)" : "");
            if (peek.dropped) assign_objects_later(targets, *drag);
            return;
        }
    }
    const std::vector<int> slots = all ? material_slots_of(*o) : std::vector<int>{material_slot_at(*o, hit->face, hit->material)};
    if (slots.empty() || slots.front() < 0) {
        g.drop_hint = "この面には割り当てられません";
        return;
    }
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    draw_object_box(dl, pos, size, cam, *o, ui::px(ui::kLineBold));
    dl->PopClipRect();
    const std::string who = object_label(*o);
    g.drop_hint = who + " の" + (all ? std::string("全部の面") : slot_name(*o, slots.front())) + "に割り当て" +
                  (drag->make ? " (新しい質感)" : "") + (all ? "" : "\nShift: 全部の面 (選択中の物の上なら選択中の全部)") +
                  (!all && o->type == ObjectType::Model ? "\nCtrl: このメッシュだけ" : "");
    if (peek.dropped) drop_material_later(o->id, slots, *drag);
}

// 視点へモデルの一覧のマスを落とす (M2-33): 離した所の、Z = 0 の面に置く (面が見えない向きなら原点)
void handle_model_drop(ImVec2 pos, ImVec2 size) {
    std::string key;
    const ui::DropPeek peek = ui::drop_peek(kModelPayload, &key);
    if (!peek.hovering) return;
    g.drop_hint = "離した所 (Z = 0 の面) に置きます";
    if (!peek.dropped) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ViewRay ray = view_ray(view_camera(size), size.x, size.y, {mouse.x - pos.x, mouse.y - pos.y});
    Vec3 at{};
    if (ray.ok && std::fabs(ray.dir.z) > 0.05f) {  // 真横に近いと、とても遠くに置かれる
        const float t = -ray.origin.z / ray.dir.z;
        if (t > 0.0f) at = {std::round(ray.origin.x + ray.dir.x * t), std::round(ray.origin.y + ray.dir.y * t), 0.0f};
    }
    add_model_item_later(key, at);
}

// 視点の右クリックのメニュー (一覧の行・何も無い所と同じ中身。M2-2)
void view_menu() {
    if (g.view_menu_object) {
        object_menu();
        return;
    }
    if (menu_command(Command::Add, kAddMenuHelp, true, "オブジェクトを追加")) open_add_menu();
    if (menu_command(Command::Paste, "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
}

void handle_view_mouse(ImVec2 size) {
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated() || ImGui::IsItemDeactivated()) g.orbit.reset();
    // 左クリック (ドラッグしていない): そこに写っているオブジェクトを選ぶ
    const float drag = ui::px(ui::kDragThreshold);
    // (ダブルクリックは、1 回目で出たギズモの上でも効く)
    const bool on_gizmo = g.gizmo_pressed && io.MouseClickedLastCount[ImGuiMouseButton_Left] < 2;
    if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !on_gizmo &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < drag * drag) {
        const ImVec2 mn = ImGui::GetItemRectMin();
        pick_in_view(io.MousePos.x - mn.x, io.MousePos.y - mn.y, size);
    }
    // 右クリック (ドラッグしていない。右ドラッグは回り込み): 一覧と同じメニュー (M2-2)。
    // オブジェクトの上なら、選んでいなければそれだけを選んで一覧の行のメニュー、何も無い所なら一覧の何も無い所のメニュー
    if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !io.KeyShift &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < drag * drag) {
        const ImVec2 mn = ImGui::GetItemRectMin();
        const std::string id = view_target_at(io.MousePos.x - mn.x, io.MousePos.y - mn.y, size, false);
        g.view_menu_object = !id.empty();
        if (g.view_menu_object && !is_picked(id)) select_object(id);
        ui::open_menu("##view_menu");
    }
    if (ui::begin_menu("##view_menu")) {
        view_menu();
        ui::end_menu();
    }
    if (showing_host_camera()) {
        // 本体のカメラで見ている間は、エディタのカメラを動かさない
        if (ImGui::IsItemHovered() && ((ImGui::IsMouseDragging(ImGuiMouseButton_Right) && ImGui::IsItemActive()) || io.MouseWheel != 0.0f)) {
            notify(L"本体のカメラで見ています (カメラを動かすには「本体のカメラで見る」をオフにしてください)");
        }
        return;
    }
    // 描画カメラで見ているときは、描画カメラ (一覧のカメラ) を動かす (キーがあれば今の時間のキーへ)
    Object* render_cam = viewing_render_camera() ? active_camera_object(g.eval) : nullptr;
    if (viewing_render_camera()) {
        const bool moving = ImGui::IsItemHovered() &&
                            ((ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) ||
                                                        ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) ||
                             io.MouseWheel != 0.0f);
        if (!render_cam || is_locked(g.eval, *render_cam)) {
            if (moving) {
                notify(render_cam             ? L"描画カメラがロック中なので動かせません"
                       : host_camera_linked() ? L"描画カメラがありません (カメラを追加してください)"
                                              : L"描画カメラがありません (左上の「カメラ」でエディットカメラに切り替えるか、カメラを追加してください)");
            }
            return;
        }
    }
    Camera c = view_cam_in(g.eval);
    Camera* cam = &c;
    bool moved = false;
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    // 視点の 1px が、注視点の距離で何単位か (出力の焦点距離 × 表示の倍率)
    const float focal_view = text3d::focal_px_from_fov_y(scene_h, std::clamp(cam->fov, 1.0f, 170.0f)) *
                             (static_cast<float>(g.view_frame.frame.height) / scene_h);

    const ImVec2 mouse(io.MousePos.x - ImGui::GetItemRectMin().x, io.MousePos.y - ImGui::GetItemRectMin().y);

    // 押した瞬間のフレームの動きは、押す前のもの (数えると、回し始めに絵が飛ぶ)
    if (ImGui::IsItemActive() && !ImGui::IsItemActivated() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const float dx = io.MouseDelta.x, dy = io.MouseDelta.y;
        const CameraBasis b = camera_basis(cam->position, cam->target);
        const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
                         (ImGui::IsMouseDown(ImGuiMouseButton_Right) && io.KeyShift);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !pan) {
            // 左ドラッグではカメラを動かさない (左クリックはオブジェクトを選ぶ。ドラッグは後で移動に使う)
        } else if (!pan) {
            // 右ドラッグ: 中心 (選んだ物・カーソルの下・注視点。M2-74) のまわりを回る (向きは本体のカメラ制御に合わせる)
            const ImVec2 from(mouse.x - dx, mouse.y - dy);
            if (!g.orbit) begin_orbit(&from, size);
            g.orbit->turning = true;
            if (orbit_view(*cam, io.MouseDelta)) moved = true;
        } else {
            if (g.orbit) g.orbit->turning = false;
            // 平行移動 (絵がマウスに付いてくる向き)
            const float dist = text3d::length(cam->target - cam->position);
            const Vec3 shift = (b.right * dx + b.down * dy) * (-dist / focal_view);
            cam->position = cam->position + shift;
            cam->target = cam->target + shift;
            moved = true;
        }
        if (moved && render_cam) g.view_drag_changed = true;
    }
    if (ImGui::IsItemDeactivated() && g.view_drag_changed) {
        g.view_drag_changed = false;
        g.pending_commit = true;
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        if (g.settings.wheel_lens != io.KeyCtrl) {
            // レンズ: 画角を変え、注視点の大きさを保つよう視点を前後に動かす (奥へ回すと広角)
            const float from = std::clamp(cam->fov, 1.0f, 170.0f);
            const float to = std::clamp(from * std::pow(1.1f, -io.MouseWheel), 1.0f, 150.0f);
            cam->fov = to;
            cam->position = dolly_zoom_eye(cam->position, cam->target, from, to);
            moved = true;
        } else if (dolly_camera(*cam, wheel_center(mouse, size), std::pow(0.9f, io.MouseWheel))) {
            moved = true;  // 中心 (カーソルの下・注視点。M2-74) へ寄る・離れる
        }
        if (moved && render_cam) {
            g.wheel_pending = true;
            g.wheel_deadline = std::chrono::steady_clock::now() + kWheelGap;
        }
    }
    if (!moved) return;
    g.view_dirty = true;
    g.view_turn.reset();
    if (render_cam) {
        set_world_camera(g.eval, *render_cam, c);
        g.edited = true;
    } else {
        g.edit_cam = c;  // エディットカメラ: シーンの外 (保存しない・元に戻すに積まない)
    }
}

// 視点の絵を重ねる。絵は乗算済みα。ImGui のふつうの合成だとαが 2 回掛かり、煙や半透明の縁が黒ずむ (M2-55)
void add_view_image(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImVec2 uv0, ImVec2 uv1) {
    dl->AddCallback([](const ImDrawList*, const ImDrawCmd*) {
        if (g.view_blend) g.context->OMSetBlendState(g.view_blend.Get(), nullptr, 0xffffffffu);
    }, nullptr);
    dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(g.view_srv.Get()))), mn, mx, uv0, uv1);
    dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

// 視点の絵の下に見えているものの明るさ (環境の背景を出していれば、その濃さの分だけ覆う。景色の上は、今までどおり明るい線)
BackdropTone view_tone() {
    constexpr float kScenery = 0.2f;
    const BackdropTone tone = view_backdrop::tone_of(g.settings.view.background, &g.backdrop);
    const EnvironmentBackground& bg = g.shown.environment.background;
    return bg.show ? cover_tone(tone, kScenery, bg.opacity) : tone;
}

}  // namespace

void draw_view_picture(ImDrawList* dl, ImVec2 mn, ImVec2 mx) {
    const PixelRect f = g.view_frame.frame_in_canvas();
    const float cw = static_cast<float>(g.view_frame.canvas.width), ch = static_cast<float>(g.view_frame.canvas.height);
    if (!g.view_srv || !g.has_doc || f.width < 2 || f.height < 2 || mx.x <= mn.x || mx.y <= mn.y) return;
    const float fw = static_cast<float>(f.width), fh = static_cast<float>(f.height), aspect = (mx.x - mn.x) / (mx.y - mn.y);
    const float w = std::min(fw, fh * aspect), h = std::min(fh, fw / aspect);  // 使う範囲 (枠の真ん中)
    const float x = static_cast<float>(f.x) + (fw - w) * 0.5f, y = static_cast<float>(f.y) + (fh - h) * 0.5f;
    add_view_image(dl, mn, mx, ImVec2(x / cw, y / ch), ImVec2((x + w) / cw, (y + h) / ch));
}

void draw_view() {
    const ImVec2 area = ImGui::GetContentRegionAvail(), area_min = ImGui::GetCursorScreenPos();
    const ImVec2 area_max(area_min.x + area.x, area_min.y + area.y);
    if (!ImGui::IsAnyItemActive()) g.orbit.reset();
    if (advance_view_turn()) g.extra_frames = std::max(g.extra_frames, 2);
    // 区画いっぱいに描き、その中に出力の枠を置く。物の大きさは、枠を出さないとき (エディットカメラなど) も同じ
    const bool framed = g.settings.view.frame && viewing_render_camera();
    if (framed != g.frame_shown) g.view_dirty = true;
    g.frame_shown = framed;
    const int aw = std::max(static_cast<int>(area.x), 1), ah = std::max(static_cast<int>(area.y), 1);
    const ViewFrame placed = layout_view_frame(aw, ah, g.scene.settings.width, g.scene.settings.height,
                                               view_frame_margin(aw, ah, ui::px(ui::kViewMargin), ui::kViewMarginRatio));
    if (!(placed == g.view_frame)) g.view_dirty = true;
    g.view_frame = placed;
    const PixelRect &canvas = placed.canvas, &frame = placed.frame;
    const ImVec2 pos(area_min.x + static_cast<float>(canvas.x), area_min.y + static_cast<float>(canvas.y));
    const ImVec2 size(static_cast<float>(canvas.width), static_cast<float>(canvas.height));
    const ImVec2 frame_min(area_min.x + static_cast<float>(frame.x), area_min.y + static_cast<float>(frame.y));
    const ImVec2 frame_max(frame_min.x + static_cast<float>(frame.width), frame_min.y + static_cast<float>(frame.height));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    view_backdrop::draw(dl, area_min, area_max, frame_min, frame_max, g.settings.view.background, &g.backdrop, ui::px(ui::kBackdropCell));
    if (ensure_view_texture()) add_view_image(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
    const BackdropTone tone = view_tone();
    dl->PushClipRect(area_min, area_max, true);
    // 床のグリッド (12/22): y = 0 の面の線を重ねる (描いた絵の深度で、物の奥の線は隠す。描画には出ない)。
    // セルの幅は視点から注視点までの距離に合わせ、真ん中は注視点の下に寄せる。X・Z の軸は軸の色
    if (g.settings.view.grid) {
        view_backdrop::by_tone(dl, area_min, area_max, frame_min.y, frame_max.y, tone, [&](bool dark) {
            view_grid_gpu::draw(dl, pos, size, view_camera(size), ui::px(ui::kLine), dark);
        });
    }
    if (framed) draw_output_frame(dl, area_min, area_max, tone);
    else g.view_label_min = g.view_label_max = area_min;
    draw_selection_box(dl, pos, size);
    draw_light_marks(dl, pos, size);
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("view", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    handle_material_drop(dl, pos, size);
    handle_model_drop(pos, size);
    const float gizmo_len = ui::px(ui::kGizmoLength);
    GizmoTarget target = gizmo_target();
    GizmoFrame gizmo;
    if (const std::optional<GizmoFrame> lg = letter_gizmo(size, gizmo_len)) {
        // 文字を選んでいる (M2-10): オブジェクトのギズモの代わりに、選んだ文字を動かすギズモ
        gizmo = *lg;
        handle_letter_gizmo(size, gizmo);
        if (g.letter_dragging) {
            if (const std::optional<GizmoFrame> now = letter_gizmo(size, gizmo_len)) gizmo = *now;
        }
        target = {};
        dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        draw_pivot(dl, pos, gizmo);
        draw_gizmo(dl, pos, gizmo);
        dl->PopClipRect();
    } else {
        if (g.letter_dragging) g.pending_commit = true;  // 文字のドラッグの途中で選択が外れた: そこまでを確定
        g.letter_dragging = false;
        if (target) gizmo = make_gizmo(*target.scene, *target.object, g.gizmo_mode, view_camera(size), size.x, size.y, gizmo_len);
        handle_gizmo(size, gizmo, target);
    }
    if (target && g.gizmo_dragging) {
        // 動かした値でギズモを描き直す
        if (const GizmoTarget moved = gizmo_target()) {
            gizmo = make_gizmo(*moved.scene, *moved.object, g.gizmo_mode, view_camera(size), size.x, size.y, gizmo_len);
        }
    }
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    if (target) {
        draw_pivot(dl, pos, gizmo);
        draw_gizmo(dl, pos, gizmo);
    }
    draw_snap_mark(dl, pos, size);
    draw_gizmo_amount(dl, pos, size);
    dl->PopClipRect();
    handle_view_mouse(size);
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    draw_orbit_center(dl, pos, size);
    dl->PopClipRect();
}

}  // namespace scene3d::plugin::editor
