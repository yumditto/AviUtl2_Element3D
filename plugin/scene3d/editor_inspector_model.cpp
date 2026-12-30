// 右の設定: 読み込んだモデル (ファイル・メッシュ・質感スロット) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	読み込んだモデル (S4-7)
//---------------------------------------------------------------------
// モデルのファイルを探して読む (見つからなければ null)
std::shared_ptr<const ModelFile> find_model_file(const Object& o) {
    const std::optional<FileStamp> stamp = find_asset(o.model.file, project_file());
    return stamp ? state().shapes.models.get(*stamp) : nullptr;
}

void draw_model_file_section(Object& o, const BuiltShape* shape) {
    ModelProps& m = o.model;
    const ModelFormat format = model_format_of(m.file.path);
    ui::prop_row("ファイル", "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
    ui::value_text(m.file.empty() ? "(なし)" : m.file.path.c_str());
    if (ui::button("ファイルを選択...", "別のファイルに替えます。質感はファイルのものに読み直します")) {
        later([id = o.id] {
            const std::wstring chosen = choose_model_file();
            if (chosen.empty()) return;
            const std::string path = u8(chosen);
            const std::shared_ptr<const ModelFile> file = load_model(path);
            for (Object& x : g.scene.objects) {
                if (x.id != id) continue;
                x.model.file = make_asset_path(path, project_file());
                reload_model_materials(g.scene, x, *file);
                if (file->ok()) prune_mesh_slots(x, file->meshes);  // 新しいファイルに無いメッシュの割り当ては外す (M1-7)
            }
            structure_changed();
        });
    }
    ImGui::SameLine();
    if (ui::button("再読み込み", "ファイルを書き換えた・見つからなかったファイルを置いたときに読み直します")) {
        g.request_shapes = true;
        g.view_dirty = true;
    }
    if (!shape) {
        ui::note("読み込み中...");
    } else if (!shape->error.empty()) {
        ui::error((shape->error + " (代わりの箱を出しています)").c_str());
    } else if (shape->model) {
        const ModelFile& f = *shape->model;
        std::string info = model_format_label(f.format);
        if (f.format == ModelFormat::Svg) {
            info += "・図形 " + with_commas(f.svg.size());
        } else {
            info += "・" + with_commas(f.triangle_count) + " 三角形";
        }
        info += "・質感 " + std::to_string(f.materials.size());
        if (!f.meshes.empty()) info += "・メッシュ " + with_commas(f.meshes.size());
        ui::note(info.c_str());
        for (const std::string& n : f.notes) ui::warn(n.c_str());
    }
    check("大きさを合わせる",
          "一番長い辺を「大きさ」にし、形の中心を原点に置きます。オフにするとファイルの単位と原点のまま"
          " (別々に書き出した部品の位置関係が合います)",
          &m.fit);
    ui::begin_disabled(!m.fit);
    num("大きさ", m.fit ? "一番長い辺の長さ" : "「大きさを合わせる」がオフのときは使いません", &m.size,
        ui::Num{1.0f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 1000.0f), 400.0f);
    ui::end_disabled();
    ui::begin_disabled(m.fit);
    const bool svg = format == ModelFormat::Svg;
    num("1 単位",
        m.fit ? "「大きさを合わせる」がオンのときは使いません"
        : svg ? "SVG の 1px をシーンのこの長さにします"
              : "ファイルの 1 単位 (glTF は 1m) をシーンのこの長さにします",
        &m.units, {0.1f, 0.001f, 100000.0f, "%.3f"}, svg ? 1.0f : 100.0f);
    ui::end_disabled();
    check("両面", "裏からも見えるようにします (面の向きがそろっていないモデル・薄い板)。ファイルで両面の質感は、オフでも裏から見えます",
          &m.double_sided);
}

void draw_model_extrude_section(Object& o) {
    num_key("奥行き", "押し出す厚み", &o.model.depth, ui::Num{0.5f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 200.0f), 40.0f, o.id + ".model.depth");
    draw_bevel_rows(o);
}

// 質感スロットの名前 (質感 1〜。ファイルの質感の後ろに追加した分が続く) と、付いている質感の名前
std::string model_slot_title(const Object& o, std::size_t index) {
    const std::string* id = material_slot(const_cast<Object&>(o), kSlotModel + static_cast<int>(index));
    const Material* m = id && !id->empty() ? find_material(g.eval, *id) : nullptr;
    return "質感 " + std::to_string(index + 1) + ": " + (m ? (m->name.empty() ? "(名前なし)" : m->name) : index > 0 ? "質感 1 と同じ" : kNoMaterial);
}

}  // namespace

// 選んだメッシュに質感を割り当てる (元のシーンで。Undo 1 回で戻る)
void assign_meshes_later(const std::string& object_id, std::vector<std::string> meshes, const MaterialDrag& drag) {
    later([object_id, meshes = std::move(meshes), drag] {
        for (Object& x : g.scene.objects) {
            if (x.id != object_id || meshes.empty()) continue;
            const std::string id = drag.make ? add_material(g.scene, *drag.make) : drag.id;
            if (!assign_mesh_material(g.scene, x, meshes, id).empty()) structure_changed();
            return;
        }
    });
}

namespace {

// 直前の部品 (メッシュの行・割り当ての一覧) を、質感を落とす先にする
void mesh_drop_target(const Object& o, const std::vector<std::string>& meshes) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering || meshes.empty()) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui::color::accent,
                                        ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLineBold));
    g.drop_hint = (meshes.size() == 1 ? meshes.front() : std::to_string(meshes.size()) + " 個のメッシュ") + " に割り当て" +
                  (drag->make ? " (新しい質感)" : "");
    if (peek.dropped) assign_meshes_later(o.id, meshes, *drag);
}

// 一覧の行を押したとき (Ctrl: 足す・外す、Shift: 前に押した行からの範囲。オブジェクトの一覧と同じ)
void click_mesh(const std::vector<std::string>& names, std::size_t index) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::string& name = names[index];
    if (io.KeyShift) {
        const auto from = std::find(names.begin(), names.end(), g.mesh_anchor);
        std::size_t a = from == names.end() ? index : static_cast<std::size_t>(from - names.begin());
        std::size_t b = index;
        if (a > b) std::swap(a, b);
        if (!io.KeyCtrl) g.mesh_sel.clear();
        for (std::size_t i = a; i <= b; ++i) g.mesh_sel.insert(names[i]);
        return;
    }
    if (io.KeyCtrl) {
        if (g.mesh_sel.erase(name) == 0) g.mesh_sel.insert(name);
    } else {
        g.mesh_sel = {name};
    }
    g.mesh_anchor = name;
}

// メッシュの一覧と、選んだメッシュの質感 (M1-7)
void draw_model_mesh_section(Object& o, const ModelFile& file) {
    const std::vector<std::string>& names = file.meshes;
    const std::size_t files = o.model.materials.size();
    const std::vector<int> slots = model_mesh_slots(file, o.model);  // 空なら全部ファイルのまま
    const auto slot_of = [&](std::size_t mesh) { return mesh < slots.size() ? slots[mesh] : -1; };
    std::vector<std::string> titles;  // 追加したスロットの名前
    for (std::size_t i = 0; i < o.model.slots.size(); ++i) titles.push_back(model_slot_title(o, files + i));

    std::vector<std::string> picked;  // 選んだメッシュ (ファイルの順)
    int common = -2;                  // 選んだメッシュのスロット (-2 = まだ無い、-3 = ばらばら)
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!g.mesh_sel.count(names[i])) continue;
        picked.push_back(names[i]);
        common = common == -2 || common == slot_of(i) ? slot_of(i) : -3;
    }
    ui::row_list("##meshes", static_cast<int>(names.size()), ui::kMeshListRows, [&](int row) {
        const auto i = static_cast<std::size_t>(row);
        const int s = slot_of(i);
        const bool selected = g.mesh_sel.count(names[i]) > 0;
        if (ui::list_item_sub(names[i].c_str(), s >= 0 ? titles[static_cast<std::size_t>(s)].c_str() : nullptr, selected)) {
            click_mesh(names, i);
            g.view_dirty = true;
        }
        // 選んだ行に落とせば選んだもの全部、ほかの行ならその 1 つ
        mesh_drop_target(o, selected ? picked : std::vector<std::string>{names[i]});
    });
    const std::string count = std::to_string(picked.size()) + " / " + std::to_string(names.size()) + " 個を選択";
    ui::note_inline("%s", count.c_str());
    ui::help_mark(
        "クリック: 選択\nCtrl+クリック: 追加・解除\nShift+クリック: 範囲を選択\n"
        "質感の一覧からドラッグ: その行 (選んだ行なら選んだもの全部) に割り当て");

    ui::prop_row("質感", "選んだメッシュの質感。割り当てたメッシュは、中の質感が何種類あっても 1 つの質感になります");
    ui::begin_disabled(picked.empty());
    const char* preview = picked.empty() ? "(メッシュを選択)" : common == -3 ? "(複数)" : common < 0 ? "ファイルの質感" : titles[static_cast<std::size_t>(common)].c_str();
    const auto to_slot = [&](std::string slot) {
        later([id = o.id, picked, slot = std::move(slot)] {
            for (Object& x : g.scene.objects) {
                if (x.id == id && assign_mesh_slot(x, picked, slot)) structure_changed();
            }
        });
    };
    if (ui::begin_combo("##mesh_material", preview)) {
        if (ui::menu_item("ファイルの質感", "割り当てを解除して、ファイルのとおりの質感に戻します", common == -1)) to_slot({});
        for (std::size_t i = 0; i < titles.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ui::menu_item(titles[i].c_str(), "追加した質感スロット", common == static_cast<int>(i))) to_slot(o.model.slots[i].id);
            ImGui::PopID();
        }
        ui::menu_separator();
        for (const Material& x : g.eval.materials) {
            if (is_reserved_material(x.id)) continue;
            ImGui::PushID(x.id.c_str());
            if (ui::menu_item(x.name.empty() ? "(名前なし)" : x.name.c_str())) assign_meshes_later(o.id, picked, {x.id, std::nullopt, x.name});
            ImGui::PopID();
        }
        if (ui::begin_submenu("プリセットから作る")) {
            constexpr const char* mesh_help = "プリセットの新しい質感を作って割り当てます";
            if (const PresetItemPtr p = user_preset_commands(mesh_help)) assign_meshes_later(o.id, picked, preset_drag(preset_mark(PresetKind::Material, p->key())));
            if (const SelectChoice* c = builtin_preset_commands(mesh_help)) assign_meshes_later(o.id, picked, preset_drag(preset_key(c->value)));
            ui::end_submenu();
        }
        ui::end_combo();
    }
    ui::end_disabled();
    mesh_drop_target(o, picked);
}

// 追加した質感スロット (M1-7)。値は質感の一覧で選んで変える (左の絵を押す)
void draw_model_added_slots(Object& o, const ModelFile* file) {
    const std::size_t files = o.model.materials.size();
    for (std::size_t i = 0; i < o.model.slots.size(); ++i) {
        const std::string slot = o.model.slots[i].id;
        const auto users = std::count_if(o.model.meshes.begin(), o.model.meshes.end(), [&](const ModelMeshSlot& m) { return m.slot == slot; });
        const std::string title = model_slot_title(o, files + i) + " (追加)###model_slot_" + slot;
        if (!ui::section(title.c_str())) continue;
        ImGui::PushID(slot.c_str());
        slot_material_row(o, kSlotModel + static_cast<int>(files + i), "質感",
                          "この質感スロットに付ける質感。値は左の絵を押して変えます。下の質感の一覧からドラッグしても割り当てられます",
                          "質感 1 と同じ");
        ui::note_inline("メッシュ %d 個で使用", static_cast<int>(users));
        if (ui::button("質感スロットを削除", "使っているメッシュはファイルの質感に戻ります (質感は一覧に残ります)")) {
            later([id = o.id, slot] {
                for (Object& x : g.scene.objects) {
                    if (x.id == id && remove_model_slot(x, slot)) structure_changed();
                }
            });
        }
        ImGui::PopID();
    }
    const bool can = file && file->meshes.size() >= 2;
    ui::begin_disabled(!can);
    if (ui::button("質感スロットを追加", can ? "メッシュに割り当てるための質感スロットを足します。下の「メッシュ」で選んで割り当てます"
                                             : "メッシュが 2 つ以上あるモデルで使えます (SVG は色ごとの質感を使います)")) {
        later([id = o.id] {
            for (Object& x : g.scene.objects) {
                if (x.id == id && !add_model_slot(x).empty()) structure_changed();
            }
        });
    }
    ui::end_disabled();
}

void draw_model_material_sections(Object& o, const BuiltShape* shape) {
    static const std::vector<SelectChoice> presets = [] {
        std::vector<SelectChoice> c{{"ファイルの値", -1}};
        const std::vector<SelectChoice>& rest = preset_choices();
        c.insert(c.end(), rest.begin(), rest.end());
        return c;
    }();
    const ModelFile* file = shape && shape->model && shape->model->ok() ? shape->model.get() : nullptr;
    for (std::size_t i = 0; i < o.model.materials.size(); ++i) {
        Material* mat = nullptr;
        for (Material& x : g.eval.materials) {
            if (x.id == o.model.materials[i]) mat = &x;
        }
        char title[256];
        std::snprintf(title, sizeof(title), "質感 %zu: %s###model_material%zu", i + 1, mat ? mat->name.c_str() : i > 0 ? "質感 1 と同じ" : kNoMaterial, i);
        if (!ui::section(title, i < 3)) continue;
        ImGui::PushID(static_cast<int>(i));
        // 一覧の質感に付け替える (M1-3)。付け替え・プリセットで質感の並びが変わるので、下の項目は探し直す
        slot_material_row(o, kSlotModel + static_cast<int>(i), "質感",
                          "この質感の枠に付ける質感。下の質感の一覧からドラッグしても割り当てられます",
                          i > 0 ? "質感 1 と同じ" : nullptr);
        mat = nullptr;
        for (Material& x : g.eval.materials) {
            if (x.id == o.model.materials[i]) mat = &x;
        }
        if (!mat) {
            ui::note(i > 0 ? "割り当てなし (質感 1 と同じに描きます)" : "割り当てなし (白 (非金属) で描きます)。「質感を読み直し」で作り直せます");
            ImGui::PopID();
            continue;
        }
        text_row("名前", "質感の名前 (ファイルの質感の名前・SVG は色)", &mat->name);
        int current = mat->preset ? static_cast<int>(*mat->preset) : -1;
        if (select_row("種類", "ファイルの値のままか、プリセットの質感に替えます", &current, presets)) {
            Material n;
            if (current < 0) {
                n = model_file_material(file ? *file : ModelFile{}, i, o.model);
            } else {
                const auto preset = static_cast<text3d::MaterialPreset>(current);
                // カラーメタルは今の色を引き継ぐ (白い金属に色を掛ける)
                n = make_preset_material(mat->id, preset, 1.0f,
                                         preset == text3d::MaterialPreset::ColorMetal ? mat->base_color : Vec3{1.0f, 1.0f, 1.0f});
            }
            n.id = mat->id;
            n.name = mat->name;
            *mat = std::move(n);
        }
        const bool custom = !mat->preset;
        if (custom || *mat->preset == text3d::MaterialPreset::ColorMetal) {
            material_color_row(*mat, "色", custom ? "下地の色 (金属なら映り込みの色)" : "金属の色");
        }
        if (custom) {
            num_key("金属感", "0% = プラスチックなど、100% = 金属", &mat->metallic, percent(0.5f, 0.0f, 100.0f), 0.0f,
                    mat->id + ".metallic");
            num_key("粗さ", "0% = 鏡のようにくっきり映る、100% = つや消し", &mat->roughness, percent(0.5f, 0.0f, 100.0f),
                    0.5f, mat->id + ".roughness");
        }
        ImGui::PopID();
    }
    draw_model_added_slots(o, file);
    if (o.model.materials.size() > 1 || file) {
        if (ui::button("質感を読み直し", "質感をすべてファイルの値と画像に戻します。ファイルの質感の数が変わったときも合わせます")) {
            later([id = o.id] {
                for (Object& x : g.scene.objects) {
                    if (x.id != id) continue;
                    const std::shared_ptr<const ModelFile> f = find_model_file(x);
                    if (f && f->ok()) reload_model_materials(g.scene, x, *f);
                }
                structure_changed();
            });
        }
    }
}

}  // namespace

void draw_model_sections(Object& o, ObjectTab tab) {
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(o.id) : nullptr;
    if (tab == ObjectTab::Place) {
        if (ui::section("モデル")) draw_model_file_section(o, shape.get());
        if (model_format_of(o.model.file.path) == ModelFormat::Svg && ui::section("押し出し")) draw_model_extrude_section(o);
    }
    if (g.mesh_owner != o.id) {
        g.mesh_owner = o.id;
        g.mesh_sel.clear();
        g.mesh_anchor.clear();
    }
    if (tab != ObjectTab::Material) return;
    draw_model_material_sections(o, shape.get());
    const ModelFile* file = shape && shape->model && shape->model->ok() ? shape->model.get() : nullptr;
    if (file && file->meshes.size() >= 2 && ui::section("メッシュ")) draw_model_mesh_section(o, *file);
}

}  // namespace scene3d::plugin::editor
