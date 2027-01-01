// 設定の 1 行 (名前の左のキーの印・数値・色・選ぶ一覧) と、変えた値の確定の見張り (docs/code-map.md)
#include "editor_internal.hpp"

#include "scene3d/keyframe_edit.hpp"

namespace scene3d::plugin::editor {

//---------------------------------------------------------------------
//	画面: 編集の確定の見張り
//---------------------------------------------------------------------
// 値の部品の結果を見る。changed: 値が変わった (形が変わるかもしれないので形を頼み直す)。
// finished: 変え終わった (ドラッグ・入力欄は離したとき、選択・スイッチ・ボタンは押したとき) → 確定する
void track(const ui::Edit& e) {
    if (e.changed) {
        g.request_shapes = true;
        g.view_dirty = true;
        g.edited = true;
    }
    if (e.finished) g.pending_commit = true;
}
// ボタンなど、押したらすぐ確定する変更
void track(bool changed) {
    ui::Edit e;
    e.changed = e.finished = changed;
    track(e);
}

namespace {

//---------------------------------------------------------------------
//	画面: 右の設定の 1 行 (名前の左のキーの印・キーを打つ値)
//---------------------------------------------------------------------
// target のどれかの成分がコントロールに結び付いているか (1 から始まるコントロールの番号。無ければ 0)
int bound_control(const std::string& target) {
    for (std::size_t c = 0; c < g.scene.controls.size(); ++c) {
        for (const ControlBinding& b : g.scene.controls[c].bindings) {
            if (b.target == target) return static_cast<int>(c) + 1;
        }
    }
    return 0;
}

}  // namespace

// キーを打てる値の行を始める。キーの印 (◇ / ◆) を押すと今の時間にキーを打つ (キーがあれば消す)。
// コントロールで動かしている値は、値の部品を薄くする (end_key_row で戻す)
void key_row(const char* label, const char* help, const std::string& target) { key_row(label, help, std::vector<std::string>{target}); }
// targets がいくつかあれば (複数の文字を選んでいるとき。M2-82)、印は先頭のもので、押すと全部に打つ・全部から消す
void key_row(const char* label, const char* help, const std::vector<std::string>& targets) {
    const std::string& target = targets.front();
    const Track* tr = find_track(g.scene, target);
    const int key = tr ? find_key(*tr, g.time, key_tolerance()) : -1;
    const int control = bound_control(target);
    const ui::KeyMark mark = control > 0 ? ui::KeyMark::Control
                             : key >= 0  ? ui::KeyMark::OnKey
                             : tr        ? ui::KeyMark::Animated
                                         : ui::KeyMark::Off;
    if (ui::prop_row(label, help, mark, control)) {
        for (const std::string& t : targets) {
            const Track* track_of = find_track(g.scene, t);
            const int at = track_of ? find_key(*track_of, g.time, key_tolerance()) : -1;
            if (key >= 0) {
                if (at >= 0) remove_key(g.scene, t, at);
            } else if (at < 0 && bound_control(t) == 0) {
                set_key(g.scene, t, snap_time(g.time), read_property(g.eval, t), key_tolerance());
            }
        }
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
    ui::begin_disabled(control > 0);
}
void end_key_row() { ui::end_disabled(); }

// 数値 1 つ (キーを打てない)
bool num(const char* label, const char* help, float* v, const ui::Num& n, float reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 数値 1 つ (キーを打てる)
bool num_key(const char* label, const char* help, float* v, const ui::Num& n, float reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 色 (sRGB で持つ値。初めは白。キーを打てる)
void srgb_key(const char* label, const char* help, Vec3* v, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float rgb[3] = {v->x, v->y, v->z};
    const float white[3] = {1.0f, 1.0f, 1.0f};
    const ui::Edit e = ui::color_edit("##v", rgb, white);
    if (e.changed) *v = {rgb[0], rgb[1], rgb[2]};
    ImGui::PopID();
    end_key_row();
    track(e);
}
// X・Y・Z (キーを打てる)
// link: 値の左にリンクのアイコン (オンなら 3 つが同じ比率で動く)
bool vec3_key(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset, const std::string& target,
              bool* link) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r, link);
    if (e.changed) *v = {a[0], a[1], a[2]};
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 整数 1 つ (キーを打てない)
bool int_num(const char* label, const char* help, int* v, float speed, int lo, int hi, const char* unit, int reset, ui::Range usual) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_int("##v", v, speed, lo, hi, unit, reset, usual);
    ImGui::PopID();
    track(e);
    return e.changed;
}
// オン・オフ
bool check(const char* label, const char* help, bool* v) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::check("##v", v);
    ImGui::PopID();
    track(e);
    return e.changed;
}

// 文字の入力
bool text_row(const char* label, const char* help, std::string* s) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::text_input("##v", s);
    ImGui::PopID();
    track(e);
    return e.changed;
}

// エディタだけの設定 (シーンには入らない。元に戻すの履歴にも積まない)
bool option(const char* label, const char* help, bool* v) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const bool c = ui::check("##v", v).changed;
    ImGui::PopID();
    return c;
}

// X・Y・Z (キーを打てない)
bool vec3_row(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r);
    if (e.changed) *v = {a[0], a[1], a[2]};
    ImGui::PopID();
    track(e);
    return e.changed;
}

// 使えない項目の説明: 理由を先に出す
const char* unless(bool usable, const char* reason, const char* help) { return usable ? help : reason; }

// % で見せる値 (中は割合)
ui::Num percent(float speed, float lo, float hi) { return {speed, lo, hi, "%.1f", "%", 100.0f}; }

std::string count_summary(std::size_t n, const char* unit) { return n > 0 ? std::to_string(n) + unit : std::string(); }
std::string percent_summary(float ratio) { return std::to_string(std::lround(ratio * 100.0f)) + "%"; }
std::string on_off_summary(bool on) { return on ? "オン" : "オフ"; }

// 3 桁ごとに , を入れる
std::string with_commas(std::size_t n) {
    std::string d = std::to_string(n);
    for (int i = static_cast<int>(d.size()) - 3; i > 0; i -= 3) d.insert(static_cast<std::size_t>(i), ",");
    return d;
}

// 一覧から選ぶ (SelectChoice の値。名前と値が enum の並びと違う一覧)
bool select_row(const char* label, const char* help, int* value, const std::vector<SelectChoice>& choices) {
    const char* preview = "";
    for (const SelectChoice& c : choices) {
        if (c.value == *value) preview = c.label.c_str();
    }
    ui::prop_row(label, help);
    ImGui::PushID(label);
    bool changed = false;
    if (ui::begin_combo("##v", preview)) {
        for (const SelectChoice& c : choices) {
            if (ui::menu_item(c.label.c_str(), nullptr, c.value == *value) && c.value != *value) {
                *value = c.value;
                changed = true;
            }
        }
        ui::end_combo();
    }
    ImGui::PopID();
    track(changed);
    return changed;
}

}  // namespace scene3d::plugin::editor
