// 右の設定: 質感 (値・テクスチャ・シェーダー)、質感の枠の行・割り当て・ドラッグ (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "common.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/object_edit.hpp"
#include "text3d/builtin_image.hpp"
#include "text3d/surface_shader.hpp"

namespace scene3d::plugin::editor {

// 質感を指している枠の数 (1 フレームに 1 回だけ数える。M1-1)
int material_users(const std::string& id) {
    static int frame = -1;
    static std::unordered_map<std::string, int> counts;
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        counts = material_use_counts(g.eval);
    }
    const auto it = counts.find(id);
    return it == counts.end() ? 0 : it->second;
}

namespace {

// 枠の質感をほかの枠・物と共有しているときの「共有を解除」(M1-1。複製した物は質感を共有する)。
// 押したら元のシーンで質感を複製して (値とキー) この枠だけを付け替える
void unshare_material_button(Object& o, int slot) {
    const std::string* id = material_slot(o, slot);
    if (!id || id->empty() || is_reserved_material(*id)) return;
    const int users = material_users(*id);
    if (users < 2) return;
    char help[256];
    std::snprintf(help, sizeof(help), "この質感は %d か所で共有しています。この枠だけ質感を複製して付け替えます (キーも写します)", users);
    ImGui::PushID(slot);
    if (ui::button("共有を解除", help)) {
        later([oid = o.id, slot] {
            for (Object& x : g.scene.objects) {
                if (x.id == oid && !make_slot_material_unique(g.scene, x, slot).empty()) structure_changed();
            }
        });
    }
    ImGui::PopID();
}

//---------------------------------------------------------------------
//	質感の窓 (M1-3): サムネイル・プレビュー・ドラッグ＆ドロップ (docs/m1-material-design.md 6 章)
//---------------------------------------------------------------------
// プレビューの文字の書体 (ダイアログの文字と同じ。無ければ既定)
std::string preview_font() { return g.has_look ? g.look.text.font : std::string(); }

}  // namespace

// 質感のサムネイル (球か宝石。描けていなければ 0。size: px)。in_row: 枠の行の小さな絵 (一覧の絵と大きさが違うので別に持つ)
ImTextureID material_thumb(const Material& m, float size, bool in_row) {
    const int n = std::max(static_cast<int>(std::lround(size)), 1);
    return g.thumbs.get((in_row ? "s:" : "m:") + m.id, make_material_preview_scene(g.eval, m, PreviewShape::Auto), n);
}
ImTextureID preset_thumb(const std::string& key, float size) {
    const int n = std::max(static_cast<int>(std::lround(size)), 1);
    std::optional<Material> m = preset_material_of(key);
    if (!m) return {};
    m->id = "_preset";
    return g.thumbs.get(key, make_material_preview_scene(g.eval, *m, PreviewShape::Auto), n);
}

Material* eval_material(std::string_view id) {
    for (Material& m : g.eval.materials) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

// 質感を選んで右の設定に出す (下の区画は質感のタブにして、その質感の見える列へ)
void select_material(const std::string& id) {
    g.sel = Selection::Material;
    g.sel_material = id;
    g.sel_preset.clear();
}

namespace {

void open_material(const std::string& id) {
    g.arrange.now().tab = BottomTab::Materials;
    if (g.material_list == MaterialList::Presets ||
        (g.material_list == MaterialList::Unused && material_users(id) > 0)) {
        g.material_list = MaterialList::Scene;
    }
    select_material(id);
}

}  // namespace

std::optional<MaterialDrag> parse_material_drag(const std::string& payload) {
    if (payload.size() < 3 || payload[1] != ':') return std::nullopt;
    MaterialDrag d;
    if (payload[0] == 'm') {
        d.id = payload.substr(2);
        const Material* m = find_material(g.eval, d.id);
        if (!m) return std::nullopt;
        d.name = m->name;
        return d;
    }
    d.make = preset_material_of(payload);
    if (!d.make) return std::nullopt;
    d.name = d.make->name;
    return d;
}

// プリセットを割り当てるとき (メニューから)
MaterialDrag preset_drag(const std::string& key) {
    MaterialDrag d;
    d.make = preset_material_of(key);
    if (d.make) d.name = d.make->name;
    return d;
}

// 枠の名前 (前面・ベベル…・縁取りN・モデルは「質感N」)
std::string slot_name(const Object& o, int slot) {
    if (slot >= kSlotModel) return "質感" + std::to_string(slot - kSlotModel + 1);
    if (slot >= kSlotBorder) return "縁取り" + std::to_string(slot - kSlotBorder + 1);
    return material_slot_label(o, slot);
}

namespace {

// 3Dテキストの縁取りの枠を、ダイアログの縁取りの数だけ用意する (元のシーンに。割り当てる前に呼ぶ。M1-10)
void reserve_text_slots() {
    if (!g.has_look) return;
    for (Object& x : g.scene.objects) {
        if (x.id == kTextObjectId) reserve_text_borders(x, g.look.border_count);
    }
}

}  // namespace

// 落とした質感を枠に割り当てる (元のシーンで。プリセットならその新しい質感を作る。Undo 1 回で戻る)
void drop_material_later(const std::string& object_id, std::vector<int> slots, const MaterialDrag& drag) {
    later([object_id, slots = std::move(slots), drag] {
        reserve_text_slots();
        for (Object& x : g.scene.objects) {
            if (x.id != object_id) continue;
            // 選択は変えない (続けてほかのプリセット・面へ落とせるように)。作った質感は一覧の「シーン」に出る
            if (drop_material(g.scene, x, slots, drag.id, drag.made()).empty()) return;
            structure_changed();
            return;
        }
    });
}

// オブジェクトの全部の枠にまとめて割り当てる (M1-7。元のシーンで。Undo 1 回で戻る)
void assign_objects_later(std::vector<std::string> ids, const MaterialDrag& drag) {
    later([ids = std::move(ids), drag] {
        reserve_text_slots();
        if (!assign_material_to_objects(g.scene, ids, drag.id, drag.made()).empty()) structure_changed();
    });
}

// 質感の一覧の右クリック: 最後に選んでいたオブジェクトにまとめて割り当てる (質感を選ぶとオブジェクトの選択は隠れるが、覚えている)
void assign_picked_command(const MaterialDrag& drag) {
    const std::vector<std::string> targets = material_targets(g.eval, g.picked);
    std::string label = "オブジェクトに割り当て";
    if (targets.size() == 1) {
        const Object* o = find_object(g.eval, targets.front());
        label = std::string("「") + object_label(*o) + "」に割り当て";
    } else if (targets.size() >= 2) {
        label = "選択中の " + std::to_string(targets.size()) + " 個に割り当て";
    }
    label += "###assign_picked";
    if (ui::command(label.c_str(), nullptr,
                    targets.empty() ? "先に一覧か視点でオブジェクトを選びます (ロック中の物には割り当てられません)"
                                    : "全部の面に割り当てます。グループなら中の物すべて",
                    !targets.empty())) {
        assign_objects_later(targets, drag);
    }
}

namespace {

// 直前の部品 (質感の枠の行) を、質感を落とす先にする
void slot_drop_target(const Object& o, int slot) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(mn, mx, ui::color::accent, ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLineBold));
    g.drop_hint = slot_name(o, slot) + "に割り当て" + (drag->make ? " (新しい質感)" : "");
    if (peek.dropped) drop_material_later(o.id, {slot}, *drag);
}

}  // namespace

// 運んでいる質感の吹き出し: 名前と、落とす先 (視点・枠の行が同じフレームの前に書いた説明)
std::string drag_label(const std::string& name) { return g.drop_hint.empty() ? name : name + "\n" + g.drop_hint; }

// 質感の枠の 1 行: サムネイル (押すと一覧でその質感を選ぶ) + 質感の名前の一覧 (シーンの質感・プリセットから作る・同じ)。
// 一覧の質感を落としても割り当てる。same: 空のときの名前 (「前面と同じ」など。前面は null = 「なし」)。
// 前面が空 = 「なし」: 白 (非金属) で描く (M2-12。サムネイルもその質感)。
// item: 3Dテキストの、この枠の文字の項目の質感 (空のときのサムネイルと「<same>から作る」。M1-10)
void slot_material_row(Object& o, int slot, const char* label, const char* help, const char* same,
                       const Material* item) {
    const std::string* id = material_slot(o, slot);
    if (!id) return;
    const Material* m = id->empty() ? nullptr : find_material(g.eval, *id);
    const std::string current = m ? m->id : std::string();
    const char* empty_name = same ? same : kNoMaterial;
    const char* preview = m ? (m->name.empty() ? "(名前なし)" : m->name.c_str()) : empty_name;
    ui::prop_row(label, help);
    ImGui::PushID(label);
    static const Material kNone = [] {
        Material x = make_named_preset(kUnassignedLook);
        x.id = "_none";  // サムネイルの鍵
        return x;
    }();
    const Material* pictured = m ? m : item ? item : same ? nullptr : &kNone;
    if (ui::image_button("##thumb", pictured ? material_thumb(*pictured, ImGui::GetFrameHeight(), true) : ImTextureID{},
                         m ? "下の質感の一覧でこの質感を選び、右の設定に項目を出します" : nullptr) &&
        m) {
        open_material(current);
    }
    slot_drop_target(o, slot);
    ImGui::SameLine(0.0f, ui::px(ui::space::xs));
    if (ui::begin_combo("##material", preview)) {
        // 割り当ての解除 (M1-7): 枠を空にする。質感は消えず、一覧に残る
        if (ui::menu_item(empty_name,
                          same ? "割り当てを解除します (質感は一覧に残ります)"
                               : "割り当てを解除して白 (非金属) にします (質感は一覧に残ります)",
                          !m) &&
            m) {
            assign_slot_material(g.eval, o, slot, {});
            track(true);
        }
        std::string pick;
        for (const Material& x : g.eval.materials) {
            if (is_reserved_material(x.id)) continue;
            ImGui::PushID(x.id.c_str());
            if (ui::menu_item(x.name.empty() ? "(名前なし)" : x.name.c_str(), nullptr, x.id == current) && x.id != current) {
                pick = x.id;
            }
            ImGui::PopID();
        }
        if (!pick.empty()) {
            assign_slot_material(g.eval, o, slot, pick);
            track(true);
        }
        if (ui::command("新しい質感", nullptr, "白 (非金属) の新しい質感を一覧に作って割り当てます。値は左の絵を押して変えます")) {
            Material fresh = kNone;
            fresh.name = o.name;
            drop_material_later(o.id, {slot}, MaterialDrag{{}, fresh, fresh.name});
        }
        if (item && ui::command((std::string(same) + "から作る").c_str(), nullptr,
                                "今と同じ見た目の新しい質感を一覧に作って割り当てます。画像や透過などの細かい設定ができます")) {
            drop_material_later(o.id, {slot}, MaterialDrag{{}, *item, item->name});
        }
        if (ui::begin_submenu("プリセットから作る")) {
            constexpr const char* slot_help =
                "この枠だけの質感なら値をプリセットにし、ほかと共有していればプリセットの新しい質感を作ります";
            if (const PresetItemPtr p = user_preset_commands(slot_help)) {
                set_slot_values(g.eval, o, slot, place_user_preset(p->material(), project_file()));
                track(true);
            }
            if (const SelectChoice* c = builtin_preset_commands(slot_help)) {
                // カラーメタルにしたときは今の色を引き継ぐ (白い金属に色を掛けるので base_color = 色)
                const Vec3 color = m ? m->base_color : Vec3{1.0f, 1.0f, 1.0f};
                set_slot_material(g.eval, o, slot, static_cast<text3d::MaterialPreset>(c->value), color);
                track(true);
            }
            ui::end_submenu();
        }
        ui::end_combo();
    }
    slot_drop_target(o, slot);
    ImGui::PopID();
    const std::string* after = material_slot(o, slot);  // 作り直したかもしれない
    Material* mm = nullptr;
    for (Material& x : g.eval.materials) {
        if (after && !after->empty() && x.id == *after) mm = &x;
    }
    if (mm && mm->preset == text3d::MaterialPreset::ColorMetal) {
        const std::string color_label = std::string(label) + "の色";
        material_color_row(*mm, color_label.c_str(), "金属の色");
    }
    unshare_material_button(o, slot);
}

// 文字 o の面・縁取りの質感 (M1-10)。割り当てた枠は、文字の項目の質感 (look) より優先する
void draw_text_material_rows(Object& o, const TextLook& look) {
    const bool dialog = o.id == kTextObjectId;
    if (dialog) reserve_text_borders(o, look.border_count);
    const auto row = [&](int slot, const char* label, const char* help, const char* same, bool own) {
        std::optional<Material> item = text_look_material(look, slot);
        if (item) item->id = (dialog ? "_dialog" : "_item_" + o.id + "_") + std::to_string(slot);  // サムネイルの鍵
        slot_material_row(o, slot, label, help, same, own && item ? &*item : nullptr);
    };
    row(kSlotFront, "前面",
        dialog ? "手前の面の質感。質感の一覧から割り当てると、下のダイアログの質感より優先します。ほかの面の「前面と同じ」もこれ"
               : "手前の面の質感。質感の一覧から割り当てると、下の「文字の質感」より優先します。ほかの面の「前面と同じ」もこれ",
        dialog ? "ダイアログの質感" : "文字の質感", true);
    row(kSlotBevel, "ベベル", "角を削った面の質感", "前面と同じ", false);
    row(kSlotSide, "側面", "まわりの面の質感", "前面と同じ", false);
    row(kSlotBack, "背面", "奥の面の質感", "側面と同じ", false);
    const int borders = std::clamp(look.border_count, 0, text3d::kMaxBorderLayers);
    for (int i = 0; i < borders; ++i) {
        const std::string label = "縁取り" + std::to_string(i + 1);
        row(kSlotBorder + i, label.c_str(), "この縁の質感 (全部の面)。割り当てると、縁取りの項目の質感・色・発光より優先します",
            dialog ? "ダイアログの質感" : "縁取りの質感", true);
    }
}

void draw_shape_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "質感", "全部の面の質感。下の質感の一覧からドラッグしても割り当てられます", nullptr);
}

// 質感の色 (sRGB で見せる。キーを打てる)
void material_color_row(Material& m, const char* label, const char* help) {
    key_row(label, help, m.id + ".base_color");
    ImGui::PushID(label);
    float rgb[3] = {text3d::linear_to_srgb(m.base_color.x), text3d::linear_to_srgb(m.base_color.y),
                    text3d::linear_to_srgb(m.base_color.z)};
    const float reset[3] = {1.0f, 1.0f, 1.0f};
    const ui::Edit e = ui::color_edit("##v", rgb, reset);
    if (e.changed) m.base_color = text3d::srgb_to_linear(Vec3{rgb[0], rgb[1], rgb[2]});
    ImGui::PopID();
    end_key_row();
    track(e);
}

namespace {

//---------------------------------------------------------------------
//	質感の窓 (M1-3): 右の設定の質感の項目
//---------------------------------------------------------------------
// プレビュー (右の設定の上。質感が変わったときだけ描き直す)。形は 自動 (一覧と同じ) / 球 / 箱 / 文字 / 宝石
// file: 参照先のプリセットなら、その物 (画像が大きいことがあるので、裏で読んで縮めて使う)
void draw_material_preview(const Material& m, const PresetItem* file = nullptr) {
    const float size = std::floor(std::min(ImGui::GetContentRegionAvail().x, ui::px(ui::kPreviewSize)));
    const float x = ImGui::GetCursorPosX() + std::floor((ImGui::GetContentRegionAvail().x - size) * 0.5f);
    ImGui::SetCursorPosX(x);
    const Scene scene = make_material_preview_scene(g.eval, m, g.preview_shape, preview_font());
    const int px = std::max(static_cast<int>(size), 1);
    if (file) {
        PresetThumbnails::MaterialLook look;
        look.size = px;
        look.texture_size = 1024;
        look.keep = false;
        look.glyphs = g.glyphs.get();
        ui::image(g.thumbs_of(PresetKind::Material).material("preview", scene, look).tex, size);
    } else {
        ui::image(g.thumbs.get("preview", scene, px), size);
    }
    // 形はエディタの表示の設定 (シーンに入れない・元に戻すの履歴に積まない)
    static const char* const kShapes[kPreviewShapeCount] = {"自動", "球", "箱", "文字", "宝石"};  // PreviewShape の順
    ui::prop_row("プレビュー", "プレビューの形 (エディタの表示だけ。シーンには入りません)\n自動 = 光が中を通る質感は宝石、ほかは球 (一覧と同じ)");
    int shape = static_cast<int>(g.preview_shape);
    if (ui::combo("##preview_shape", &shape, kShapes, kPreviewShapeCount)) g.preview_shape = static_cast<PreviewShape>(shape);
}

// 色の行 (sRGB で見せる。キーを打てる)。target のキー
void material_rgb_row(const char* label, const char* help, Vec3* v, Vec3 reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float rgb[3] = {text3d::linear_to_srgb(v->x), text3d::linear_to_srgb(v->y), text3d::linear_to_srgb(v->z)};
    const float r[3] = {text3d::linear_to_srgb(reset.x), text3d::linear_to_srgb(reset.y), text3d::linear_to_srgb(reset.z)};
    const ui::Edit e = ui::color_edit("##v", rgb, r);
    if (e.changed) *v = text3d::srgb_to_linear(Vec3{rgb[0], rgb[1], rgb[2]});
    ImGui::PopID();
    end_key_row();
    track(e);
}

// 2 つの数値 (キーを打てる)
bool vec2_key(const char* label, const char* help, float* x, float* y, const ui::Num& n, float reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float v[2] = {*x, *y};
    const float r[2] = {reset, reset};
    const ui::Edit e = ui::drag_float2("##v", v, n, r);
    if (e.changed) {
        *x = v[0];
        *y = v[1];
    }
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}

// 画像を選ぶ窓を開き、選んだらスロットに入れる (次のフレームの初めに)
void choose_texture_later(const std::string& material, TextureKind kind) {
    later([material, kind] {
        std::wstring chosen;
        if (!choose_open_path(g.hwnd, L"質感の画像", text3d::win::kImageFileFilter, chosen)) return;
        for (Material& m : g.scene.materials) {
            if (m.id == material) set_texture_file(m, kind, make_asset_path(u8(chosen), project_file()));
        }
        g.texture_open = static_cast<int>(kind);
        structure_changed();
    });
}

// スロットの画像 (視点と同じデバイスの作り置きから)。ファイルが書き換わっていたら視点とサムネイルを描き直す
text3d::win::TextureResult slot_texture(const TextureSlot& t, TextureKind kind) {
    if (!g.device) return {};
    if (!g.textures) g.textures = text3d::win::TextureCache::for_device(g.device.Get());
    text3d::win::TextureRequest req;
    for (const std::string& c : asset_candidates(t.file, project_file())) req.paths.push_back(from_utf8(c));
    req.color = text3d::texture_is_color(kind);
    req.image = t.file.image;
    text3d::win::TextureStats stats;
    std::vector<text3d::win::TextureResult> r = g.textures->get({&req, 1}, stats);
    if (const std::uint64_t rev = g.textures->revision(); rev != g.texture_revision) {
        g.texture_revision = rev;
        g.view_dirty = true;
        g.request_shapes = true;  // 高さの画像で彫った形 (M2-29)
        g.thumbs.refresh();
        g.extra_frames = std::max(g.extra_frames, 2);
    }
    // 視点の描画は画面を組んだ後・出す前なので、そこで作り置きが入れ替わっても絵が消えないように持っておく
    if (r.front().thumb) g.texture_used.push_back(r.front().thumb);
    return std::move(r.front());
}

struct TextureSlotInfo {
    TextureKind kind;
    const char* help;
};
constexpr TextureSlotInfo kTextureSlots[] = {
    {TextureKind::BaseColor, "面の色の画像。基本色に掛けます。画像のαは、透明の扱いが切り抜き・半透明のとき不透明度に掛けます"},
    {TextureKind::Metallic, "金属感の画像 (白 = 金属)。金属感に掛けます"},
    {TextureKind::Roughness, "粗さの画像 (白 = つや消し)。粗さに掛けます"},
    {TextureKind::MetallicRoughness, "金属感 (青) と粗さ (緑) を 1 枚にまとめた画像 (ORM・ARM・glTF)。赤の AO は、同じ画像を AO にも入れると使えます"},
    {TextureKind::Normal, "細かい凹凸の画像 (法線マップ)。強さは PBR の「法線の強さ」"},
    {TextureKind::Height, "高さの画像 (白 = 面の高さ、黒 = 奥)。見る向きに合わせて模様がずれ、面がへこんで見えます。PBR の「形も凹凸」をオンにすると、形と輪郭も変わります。法線の画像が無ければ、陰影もこの画像から付けます。強さは PBR の「高さの強さ」"},
    {TextureKind::Occlusion, "すき間の陰りの画像。周りから来る光だけを減らします。強さは PBR の「AO」"},
    {TextureKind::Emission, "光る所の画像。発光色と発光の強さに掛けます"},
    {TextureKind::Opacity, "不透明度の画像 (白 = 不透明)。不透明度に掛けます。透明の扱いが切り抜き・半透明のときに効きます"},
};

// テクスチャのスロット (M1-5): 1 行 = 小さな絵 (押すと設定を開く) + ファイルの名前 (画像を選ぶ・シーンの画像・解除)
void draw_texture_slots(Material& m) {
    static const char* const kWraps[text3d::kTextureWrapCount] = {"繰り返し", "鏡", "端で止める"};
    static const char* const kChannels[] = {"赤", "緑", "青", "アルファ"};
    const TextureSlot def;
    for (const TextureSlotInfo& info : kTextureSlots) {
        const TextureKind kind = info.kind;
        const int index = static_cast<int>(kind);
        TextureSlot& t = m.texture(kind);
        const std::string label(texture_label(kind));
        ImGui::PushID(index);
        ui::prop_row(label.c_str(), info.help);
        text3d::win::TextureResult image;
        if (!t.file.empty()) image = slot_texture(t, kind);
        const bool open = g.texture_open == index && !t.file.empty();
        if (t.file.empty()) {
            if (ui::add_image_button("##add", "画像を選択")) choose_texture_later(m.id, kind);
        } else if (ui::image_button("##thumb",
                                    static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(image.thumb.Get())),
                                    open ? "この画像の設定を閉じる" : "この画像の設定を開く")) {
            g.texture_open = open ? -1 : index;
        }
        ImGui::SameLine(0.0f, ui::px(ui::space::xs));
        const std::string path = asset_shown_path(t.file);
        const std::string name = t.file.empty() ? "なし" : asset_file_name(t.file);
        if (ui::begin_combo("##file", name.c_str())) {
            if (ui::menu_item("画像を選択...")) choose_texture_later(m.id, kind);
            if (!t.file.empty() && ui::menu_item("画像を解除")) {
                set_texture_file(m, kind, {});
                track(true);
            }
            // シーンで使っている画像 (ORM を AO にも入れる など)
            std::optional<AssetPath> pick;
            for (const AssetPath& a : scene_textures(g.eval)) {
                const std::string shown = asset_shown_path(a);
                ImGui::PushID(shown.c_str());
                if (ui::menu_item(shown.c_str(), nullptr, a == t.file) && !(a == t.file)) pick = a;
                ImGui::PopID();
            }
            if (pick) {
                set_texture_file(m, kind, *pick);
                g.texture_open = index;
                track(true);
            }
            ui::end_combo();
        }
        if (!t.file.empty() && !image.error.empty()) {
            ui::error((u8(image.error) + " (この画像なしで描いています): " + path).c_str());
        }
        if (open && !t.file.empty()) {
            const std::string key = m.id + ".tex." + std::string(texture_key(kind)) + ".";
            ui::prop_row("ファイル", text3d::is_builtin_image_path(t.file.path) ? "内蔵の画像です (ファイルは要りません)"
                                     : t.file.image >= 0 ? "モデルのファイルに埋め込まれた画像です。別の画像にするときは、上の一覧の「画像を選択...」"
                                                         : "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
            const std::string size =
                image.width > 0 ? " (" + std::to_string(image.width) + "×" + std::to_string(image.height) + ")" : std::string();
            ui::value_text((path + size).c_str());
            check("有効", "オフにすると、画像を外さずに効かなくします", &t.enabled);
            if (kind != TextureKind::Normal && kind != TextureKind::Occlusion && kind != TextureKind::Height) {
                num_key("強さ", "0% = 効かない、100% = 画像どおり", &t.strength, percent(0.5f, 0.0f, 100.0f), def.strength,
                        key + "strength");
            }
            vec2_key("拡大率", "UV の拡大率 (横・縦)。2 にすると画像が 2 枚ずつ並び、半分の大きさに見えます", &t.scale_x, &t.scale_y,
                     {0.01f, -1000.0f, 1000.0f, "%.2f"}, 1.0f, key + "scale");
            vec2_key("ずらし", "画像の位置 (横・縦)。100% で画像 1 枚分。キーを打つと模様が流れます", &t.offset_x, &t.offset_y,
                     {0.5f, 0.0f, 0.0f, "%.1f", "%", 100.0f}, 0.0f, key + "offset");
            num_key("回転", "画像の中心のまわりの回転。正で時計回り", &t.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.rotation,
                    key + "rotation");
            combo_enum("貼り方", "画像の外側の描き方。鏡 = 1 枚ごとに裏返して並べる", &t.wrap, kWraps, text3d::kTextureWrapCount);
            const bool data = kind == TextureKind::Metallic || kind == TextureKind::Roughness || kind == TextureKind::Occlusion ||
                              kind == TextureKind::Opacity || kind == TextureKind::Height;
            if (data) combo_enum("チャンネル", "画像のどの色の値を使うか。白黒の画像なら赤のまま", &t.channel, kChannels, 4);
            if (kind == TextureKind::Normal) {
                check("DirectX 式", "凹凸が逆に見えるときにオン (緑の向きを裏返す)。オフ = OpenGL 式", &t.invert);
            } else if (kind == TextureKind::Roughness) {
                check("反転", "光沢 (グロス・スムースネス) の画像を粗さとして使うときにオン", &t.invert);
            } else if (kind == TextureKind::Height) {
                check("反転", "白 = 奥の画像 (深さ) を使うときや、凹凸が逆に見えるときにオン", &t.invert);
            } else if (data) {
                check("反転", "白と黒を入れ替えます", &t.invert);
            }
            if (ui::button("UV をほかの画像にも適用", "この拡大率・ずらし・回転・貼り方を、この質感のほかの画像にも写します (キーは写しません)") &&
                copy_texture_uv(m, kind) > 0) {
                track(true);
            }
        }
        ImGui::PopID();
    }
}

// シェーダーの種類 (M2-26・27。text3d::ShaderType の順)
const char* const kShaderNames[text3d::kShaderTypeCount] = {"標準",   "クリアコート",     "ヘアライン", "ラメ",         "ベルベット",
                                                            "サブサーフェス", "フレネル", "トゥーン",   "ハーフトーン", "フラット"};

// 選んでいる種類だけの設定 (標準とフラットには無い)
void draw_shader_section(Material& m, const Material& def) {
    const std::string& id = m.id;
    if (m.shader == ShaderType::Clearcoat && ui::section("クリアコート")) {
        material_rgb_row("コートの色", "下の質感に掛かる、透明な膜の色。白 = 透明。金属に濃い色を重ねるとキャンディ塗装になります", &m.clearcoat.color,
                         def.clearcoat.color, id + ".clearcoat.color");
        num_key("コートの強さ", "膜の映り込みと色の強さ。0% = 標準と同じ", &m.clearcoat.strength, percent(0.5f, 0.0f, 100.0f),
                def.clearcoat.strength, id + ".clearcoat.strength");
        num_key("コートの粗さ", "膜の映り込みのぼけ。下の質感の「粗さ」とは別です", &m.clearcoat.roughness, percent(0.5f, 0.0f, 100.0f),
                def.clearcoat.roughness, id + ".clearcoat.roughness");
    }
    if (m.shader == ShaderType::Hairline && ui::section("ヘアライン")) {
        static const char* const kShapes[text3d::kHairlineShapeCount] = {"直線", "円 (正面)", "円 (縦の軸)"};
        combo_enum("筋の形",
                   "直線 = 平行な筋、円 (正面) = 正面の中心のまわりの円 (文字・板)、円 (縦の軸) = 縦の軸のまわりの円 (円柱・回転体)",
                   &m.hairline.shape, kShapes, text3d::kHairlineShapeCount);
        const bool straight = m.hairline.shape == text3d::HairlineShape::Straight;
        ui::begin_disabled(!straight);
        num_key("筋の角度", straight ? "筋の向き。0° = 横、正で時計回り" : "筋の向き。0° = 横、正で時計回り\n筋の形が「直線」のときに効きます",
                &m.hairline.angle, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.hairline.angle, id + ".hairline.angle");
        ui::end_disabled();
        num_key("異方性", "映り込みを、筋に直角な向きへ伸ばす強さ。0% = 標準と同じ丸いハイライト", &m.hairline.anisotropy,
                percent(0.5f, 0.0f, 100.0f), def.hairline.anisotropy, id + ".hairline.anisotropy");
        num_key("筋の濃さ", "筋 1 本ずつの明暗の差", &m.hairline.streak, percent(0.5f, 0.0f, 100.0f), def.hairline.streak,
                id + ".hairline.streak");
        num_key("筋の太さ", "筋 1 本の太さ。画面で細かくなりすぎると、平らに見えます", &m.hairline.size, ui::Num{0.02f, 0.1f, 1000.0f, "%.1f", "px"}.use(0.0f, 20.0f),
                def.hairline.size, id + ".hairline.size");
    }
    if (m.shader == ShaderType::Glitter && ui::section("ラメ")) {
        material_rgb_row("ラメの色", "粒の色", &m.glitter.color, def.glitter.color, id + ".glitter.color");
        num_key("量", "粒の数。0% = 標準と同じ", &m.glitter.density, percent(0.5f, 0.0f, 100.0f), def.glitter.density,
                id + ".glitter.density");
        num_key("間隔", "粒の並ぶ間隔。粒の大きさも一緒に変わります", &m.glitter.size, ui::Num{0.05f, 0.1f, 1000.0f, "%.1f", "px"}.use(0.0f, 40.0f), def.glitter.size,
                id + ".glitter.size");
        num_key("明るさ", "粒の映り込みに掛ける倍率。上げるとブルームでにじみます", &m.glitter.strength, ui::Num{0.01f, 0.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f),
                def.glitter.strength, id + ".glitter.strength");
        num_key("ばらつき", "粒の向きのばらつき。0% = 全部の粒が面と同じ向き、100% = ばらばら", &m.glitter.spread, percent(0.5f, 0.0f, 100.0f),
                def.glitter.spread, id + ".glitter.spread");
    }
    if (m.shader == ShaderType::Subsurface && ui::section("サブサーフェス")) {
        material_rgb_row("散乱の色", "中で散った光の色。明るい成分ほど、影の側へ広くにじみます", &m.subsurface.color, def.subsurface.color,
                         id + ".subsurface.color");
        num_key("散乱の強さ", "光が影の側へにじむ強さ。0% = 標準の拡散と同じ", &m.subsurface.strength, percent(0.5f, 0.0f, 100.0f),
                def.subsurface.strength, id + ".subsurface.strength");
        num_key("散乱の広さ", "光がにじむ広さ", &m.subsurface.spread, percent(0.5f, 0.0f, 100.0f), def.subsurface.spread,
                id + ".subsurface.spread");
        num_key("裏からの光", "後ろから当たる光が透けて見える強さ (耳・ろうそく・葉)。形の厚みは見ません", &m.subsurface.through,
                percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), def.subsurface.through, id + ".subsurface.through");
    }
    if (m.shader == ShaderType::Halftone && ui::section("ハーフトーン")) {
        material_rgb_row("点の色", "暗い所の網点で基本色に掛ける色。黒なら点は真っ黒", &m.halftone.color, def.halftone.color, id + ".halftone.color");
        num_key("間隔", "網点の間隔。画面の高さが 1080px のときの大きさで、解像度を変えても見た目は同じです", &m.halftone.size,
                ui::Num{0.1f, 3.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 40.0f), def.halftone.size, id + ".halftone.size");
        num_key("角度", "網点の並ぶ向き", &m.halftone.angle, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.halftone.angle, id + ".halftone.angle");
        num_key("しきい値", "この明るさより明るい所には点が出ません。上げると点が広がります", &m.halftone.border,
                percent(0.5f, 1.0f, 1000.0f).use(0.0f, 200.0f), def.halftone.border, id + ".halftone.border");
        num_key("ハイライト", "強い映り込みを白く塗る強さ。大きさは「粗さ」で変わります", &m.halftone.highlight, percent(0.5f, 0.0f, 100.0f),
                def.halftone.highlight, id + ".halftone.highlight");
    }
    if (m.shader == ShaderType::Toon && ui::section("トゥーン")) {
        int_num("段数", "塗り分ける明るさの段の数", &m.toon.steps, 0.05f, text3d::kMinToonSteps, text3d::kMaxToonSteps, "段", def.toon.steps, {0, text3d::kMaxToonSteps});
        num_key("しきい値", "この明るさより明るい所が一番明るい段 (基本色) になります。下げると明るい段が広がります", &m.toon.border,
                percent(0.5f, 1.0f, 1000.0f).use(0.0f, 200.0f), def.toon.border, id + ".toon.border");
        num_key("ぼかし", "段の境目のぼかし。0% = くっきり、100% = なめらかにつながる", &m.toon.softness, percent(0.5f, 0.0f, 100.0f),
                def.toon.softness, id + ".toon.softness");
        num_key("ハイライト", "強い映り込みを白く塗る強さ。大きさは「粗さ」で変わります", &m.toon.highlight, percent(0.5f, 0.0f, 100.0f),
                def.toon.highlight, id + ".toon.highlight");
        material_rgb_row("影の色", "一番暗い段で基本色に掛ける色。黒なら影は真っ黒、白なら影なし", &m.toon.shadow_color, def.toon.shadow_color,
                         id + ".toon.shadow_color");
    }
    if (m.shader == ShaderType::Fresnel && ui::section("フレネル")) {
        material_rgb_row("輪郭の色", "見る向きに対して傾いた面に重ねる色", &m.fresnel.color, def.fresnel.color, id + ".fresnel.color");
        num_key("輪郭の明るさ", "輪郭の色に掛ける倍率。1 を超えるとブルームでにじみます", &m.fresnel.brightness, ui::Num{0.01f, 0.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f),
                def.fresnel.brightness, id + ".fresnel.brightness");
        num_key("強さ", "輪郭の色を重ねる割合。0% = 標準と同じ", &m.fresnel.strength, percent(0.5f, 0.0f, 100.0f), def.fresnel.strength,
                id + ".fresnel.strength");
        num_key("鋭さ", "大きいほど輪郭だけに細く、小さいほど正面まで広がります", &m.fresnel.power, ui::Num{0.02f, 0.1f, 20.0f, "%.2f"}.use(0.0f, 10.0f),
                def.fresnel.power, id + ".fresnel.power");
    }
    if (m.shader == ShaderType::Velvet && ui::section("ベルベット")) {
        material_rgb_row("毛足の色", "輪郭や光の横で光る、毛の先の色", &m.velvet.color, def.velvet.color, id + ".velvet.color");
        num_key("毛足の強さ", "毛の先の光の強さ。強いほど下地の色は暗くなります", &m.velvet.strength, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f),
                def.velvet.strength, id + ".velvet.strength");
        num_key("毛足の粗さ", "0% = 輪郭だけが光る、100% = 正面まで広がる", &m.velvet.roughness, percent(0.5f, 0.0f, 100.0f),
                def.velvet.roughness, id + ".velvet.roughness");
    }
}

}  // namespace

void draw_material_inspector() {
    Material* m = eval_material(g.sel_material);
    if (!m) {
        ui::note("質感がありません (削除されたか、元に戻しました)。下の質感の一覧から選んでください");
        return;
    }
    draw_material_preview(*m);
    const Material def;  // 初めの値 (右クリックで戻す値)
    const std::string& id = m->id;
    // シェーダーの種類が使わない項目 (M2-26。core の resolve_shader)。薄くして、理由を説明に足す
    const bool toon = m->shader == ShaderType::Toon || m->shader == ShaderType::Halftone;
    const text3d::ShaderUses shader_use = text3d::shader_uses(m->shader);
    const std::string unused = std::string("\nシェーダーが「") + kShaderNames[static_cast<int>(m->shader)] + "」のときは使いません";
    const auto shaded_num = [&](bool used, const char* label, const char* help, float* v, const ui::Num& n, float reset, const char* key,
                                bool ready = true) {
        ui::begin_disabled(!used || !ready);
        num_key(label, used ? help : (help + unused).c_str(), v, n, reset, id + key);
        ui::end_disabled();
    };
    if (ui::section("基本")) {
        text_row("名前", "一覧・枠に出る名前", &m->name);
        {
            // プリセットの値にする (id・名前・キーはそのまま)
            const int current = m->preset ? static_cast<int>(*m->preset) : -1;
            const char* preview = m->preset ? preset_name(current) : "(独自)";
            ui::prop_row("プリセット", "選ぶと全部の値をそのプリセットの値にします (名前・キー・選んだ画像はそのまま。木目・コンクリート・ホログラムと自作のプリセットは画像も入れ替えます)");
            if (ui::begin_combo("##preset", preview)) {
                if (const PresetItemPtr p = user_preset_commands("画像も含めて、全部の値をこのプリセットの値にします")) {
                    replace_material_values(*m, place_user_preset(p->material(), project_file()));
                    track(true);
                }
                if (const SelectChoice* c = builtin_preset_commands(nullptr, current)) {
                    apply_preset_values(*m, static_cast<text3d::MaterialPreset>(c->value));
                    track(true);
                }
                ui::end_combo();
            }
        }
        combo_enum("シェーダー",
                   "光の当たり方を絵にする方法\n標準 = 金属・プラスチック・ガラスなど\nクリアコート = つやのある透明な膜を重ねる (車の塗装)\n"
                   "ヘアライン = 磨いた筋に沿って映り込みが伸びる金属\nラメ = 光る粒を散らす\nベルベット = 布のように輪郭が光る\n"
                   "サブサーフェス = 光が中ににじむ (肌・ろう・大理石)\nフレネル = 標準の輪郭に色を重ねる\n"
                   "トゥーン = 明るさを段に分けて塗る\nハーフトーン = 暗い所を網点で塗る\nフラット = 光を受けず基本色のまま",
                   &m->shader, kShaderNames, text3d::kShaderTypeCount);
        material_rgb_row("基本色", "金属では映り込みの色、金属でなければ下地の色", &m->base_color, def.base_color, id + ".base_color");
        {
            const float before = m->opacity;
            if (num_key("不透明度",
                        "下げると後ろが透けます。透明の扱いが「不透明」のときに下げると「半透明」に切り替えます",
                        &m->opacity, percent(0.5f, 0.0f, 100.0f), 1.0f, id + ".opacity")) {
                follow_opacity(*m, before);
            }
        }
        shaded_num(shader_use.metallic, "金属感",
                   toon ? "0% = 当たる光の明るさで段が決まる、100% = 映り込みの明るさで段が決まる" : "0% = プラスチックなど、100% = 金属",
                   &m->metallic, percent(0.5f, 0.0f, 100.0f), def.metallic, ".metallic");
        shaded_num(shader_use.roughness, "粗さ",
                   toon ? "ハイライトと映り込みの大きさ。0% = 小さくくっきり、100% = 出ない" : "0% = 鏡のようにくっきり映る、100% = つや消し",
                   &m->roughness, percent(0.5f, 0.0f, 100.0f), def.roughness, ".roughness");
    }
    draw_shader_section(*m, def);
    if (ui::section("PBR")) {
        shaded_num(shader_use.specular, "スペキュラー", "金属でない面の映り込みの強さ。100% = 屈折率どおり、0% = 映り込みなし", &m->specular,
                   percent(0.5f, 0.0f, 100.0f), def.specular, ".specular");
        shaded_num(shader_use.specular || shader_use.transmission, "屈折率", "金属でない面の映り込みの強さと、透過したときの曲がり方 (水 1.33・ガラス 1.5・ダイヤ 2.42)", &m->ior,
                   ui::Num{0.005f, 1.0f, 3.0f, "%.3f"}.use(1.0f, 3.0f), def.ior, ".ior");
        // 法線マップ・AO の画像に掛ける値 (画像があるときだけ効く)
        ui::begin_disabled(!m->texture(TextureKind::Normal).active());
        num_key("法線の強さ", "法線の画像の凹凸の強さ。テクスチャの「法線」に画像を入れると効きます",
                &m->normal_scale, percent(0.5f, 0.0f, 400.0f).use(0.0f, 200.0f), def.normal_scale, id + ".normal_scale");
        ui::end_disabled();
        ui::begin_disabled(!m->texture(TextureKind::Height).active());
        num_key("高さの強さ", "高さの画像の白と黒の差の深さ。画像 1 枚の大きさに対する割合。テクスチャの「高さ」に画像を入れると効きます",
                &m->height_scale, percent(0.1f, 0.0f, 50.0f), def.height_scale, id + ".height_scale");
        check("形も凹凸",
              "高さの画像の分だけ形そのものを彫り、輪郭と影も凹凸にします (薄い所は突き抜けないように浅く彫ります)。オフなら面の模様だけがへこんで見えます。\n"
              "高さの強さや画像のずらしをキーで動かすと、毎フレーム彫り直すので重くなります",
              &m->relief);
        ui::end_disabled();
        shaded_num(shader_use.occlusion, "AO", "AO の画像で陰らせる強さ。テクスチャの「AO」に画像を入れると効きます", &m->occlusion,
                   percent(0.5f, 0.0f, 100.0f), def.occlusion, ".occlusion", m->texture(TextureKind::Occlusion).active());
    }
    if (ui::section("透過")) {
        shaded_num(shader_use.transmission, "透過", "下地の色の代わりに光が中を通ります (ガラス・クリスタル)。金属感が 0% のときに効きます", &m->transmission,
                   percent(0.5f, 0.0f, 100.0f), def.transmission, ".transmission");
        shaded_num(shader_use.transmission, "屈折", "透過した光の曲がり方。0% = 曲がらずまっすぐ透ける、100% = 屈折率どおり", &m->refraction,
                   percent(0.5f, 0.0f, 100.0f), def.refraction, ".refraction");
        shaded_num(shader_use.transmission, "分散", "透過した光の虹色のにじみ (赤と青で屈折率をこの値だけずらす)", &m->dispersion,
                   ui::Num{0.001f, 0.0f, 0.3f, "%.3f"}.use(0.0f, 0.3f), def.dispersion, ".dispersion");
        shaded_num(shader_use.transmission, "透けて見える割合", "透過した面の後ろにある物が見える割合 (クリスタル・ダイヤ)。残りは環境が映ります", &m->see_through,
                   percent(0.5f, 0.0f, 100.0f), def.see_through, ".see_through");
        shaded_num(shader_use.transmission, "厚み", "透過した光が通る深さ。厚いほど中が基本色に濃く染まり (100px ごとに基本色が 1 回掛かる濃さ)、透けて見える後ろのオブジェクトも大きく曲がります。0 なら後ろはまっすぐ透けます",
                   &m->thickness, ui::Num{0.5f, 0.0f, 10000.0f, "%.1f", "px"}.use(0.0f, 200.0f), def.thickness, ".thickness");
    }
    if (ui::section("発光")) {
        material_rgb_row("発光色", "自分で光る色。黒なら光りません", &m->emission, def.emission, id + ".emission");
        num_key("発光の強さ", "発光色に掛ける倍率。1 を超えるとブルームでにじみます", &m->emission_strength,
                ui::Num{0.01f, 0.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f), def.emission_strength, id + ".emission_strength");
        num_key("フレネル", "発光を、輪郭 (見る向きに対して傾いた面) ほど強くする割合。0% = どこも同じ、100% = 輪郭だけ", &m->emission_edge,
                percent(0.5f, 0.0f, 100.0f), def.emission_edge, id + ".emission_edge");
    }
    if (ui::section("テクスチャ")) draw_texture_slots(*m);
    if (ui::section("その他")) {
        static const char* const kAlphaModes[kAlphaModeCount] = {"不透明", "切り抜き", "半透明"};
        combo_enum("透明の扱い",
                   "不透明 = 不透明度を使わない、切り抜き = 不透明度がしきい値より低い所を描かない、半透明 = 不透明度だけ透ける",
                   &m->alpha_mode, kAlphaModes, kAlphaModeCount);
        ui::begin_disabled(m->alpha_mode != AlphaMode::Mask);
        num_key("切り抜きのしきい値", "透明の扱いが「切り抜き」のとき、不透明度がこれより低い所を描きません", &m->alpha_cutoff,
                percent(0.5f, 0.0f, 100.0f), def.alpha_cutoff, id + ".alpha_cutoff");
        ui::end_disabled();
        check("両面", "オンなら面を裏からも描きます (オフ = 裏面カリング。裏から見ると消える)", &m->double_sided);
        static const char* const kProjections[text3d::kUvProjectionCount] = {"UV", "平面", "三面投影"};
        combo_enum("投影",
                   "画像の貼り方。UV = 形ごとの貼り方、平面 = 正面から 1 枚、三面投影 = 前後・左右・上下から (UV の無いモデル向き)。"
                   "視点の左上の「表示」の「UV チェッカー」で見えます",
                   &m->projection, kProjections, text3d::kUvProjectionCount);
        shaded_num(shader_use.iridescence, "虹色", "映り込みの色を薄い膜の干渉の色 (シャボン玉・油膜) にします", &m->iridescence, percent(0.5f, 0.0f, 100.0f),
                   def.iridescence, ".iridescence");
        shaded_num(shader_use.iridescence, "膜の厚さ", "虹色の膜の厚さ。厚さと見る角度で色が変わります", &m->film_thickness,
                   ui::Num{1.0f, 100.0f, 1200.0f, "%.0f", "nm"}.use(0.0f, 1200.0f), def.film_thickness, ".film_thickness", m->iridescence > 0.0f);
    }
}

void draw_preset_inspector() {
    std::optional<Material> m = preset_material_of(g.sel_preset);
    if (!m) {
        ui::note("下の質感の一覧から選んでください");
        return;
    }
    m->id = "_preset";
    const PresetItemPtr file = find_user_preset(g.sel_preset);
    if (file) {
        for (std::size_t k = 0; k < m->textures.size(); ++k) m->textures[k].file = file->material().textures[k].file;  // 絶対パスのまま
    }
    draw_material_preview(*m, file.get());
    ui::note("プリセットの値は変えられません。視点の立体へドラッグするか「シーンに追加」で、このプリセットの新しい質感を作ります");
    if (ui::button("シーンに追加", "このプリセットの質感をシーンの質感の一覧に足して選びます")) add_preset_material_later(g.sel_preset);
    if (const PresetItemPtr p = find_user_preset(g.sel_preset)) {
        if (is_preset_file(*p)) {
            ImGui::SameLine();
            const std::string why = preset_delete_block(PresetKind::Material, *p);
            ui::begin_disabled(!why.empty());
            if (ui::button("削除", why.empty() ? kPresetDeleteHelp : why.c_str())) delete_preset_later(PresetKind::Material, p->key());
            ui::end_disabled();
        }
        ui::prop_row("場所", "プリセットのファイルか、PBR セットの画像の場所");
        ui::value_text(p->file.c_str());
    }
}

}  // namespace scene3d::plugin::editor
