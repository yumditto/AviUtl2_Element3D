// 右の設定: 文字アニメのカードと、追加のメニュー (docs/code-map.md)
//
// エディタの文字アニメ (Scene::text_animators): 登場・退場やディレイを、文字ごとに上から順に重ねる。値は ◇ でキーを打てる。
// 一覧はシーンに 1 本で、どの文字に掛かるかは TextAnimator::object (M2-81)。ここには、選んだ文字のものだけを出す。
// ダイアログの文字アニメは、この前に掛かる (editor_inspector_text.cpp では変えない)
#include "editor_internal.hpp"

#include <algorithm>
#include <utility>

#include "scene3d/text_anim_edit.hpp"

namespace scene3d::plugin::editor {

const char* text_anim_kind_label(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return "登場・退場";
        case TextAnimKind::Arc: return "弧に並べる";
        case TextAnimKind::Wiggle: return "ゆらぎ";
        case TextAnimKind::Wave: return "波";
        case TextAnimKind::Scatter: return "ばらつき";
        case TextAnimKind::Range: return "範囲";
        case TextAnimKind::Typewriter: return "タイプライター";
        case TextAnimKind::Delay: break;
    }
    return "ディレイ";
}

std::string text_anim_name(const Scene& scene, std::size_t index) {
    const std::vector<TextAnimator>& list = scene.text_animators;
    return numbered_name(text_anim_kind_label(list[index].kind), list, index,
                         [](const TextAnimator& a) { return std::pair<std::string_view, TextAnimKind>(a.object, a.kind); });
}

std::string text_anim_full_name(const Scene& scene, std::size_t index) {
    const std::string name = text_anim_name(scene, index);
    const std::string& owner = scene.text_animators[index].object;
    const Object* text = owner == kTextObjectId ? nullptr : find_object(scene, owner);
    return text ? std::string(object_label(*text)) + ": " + name : "文字アニメ (" + name + ")";
}

ui::Icon text_anim_icon(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return ui::Icon::Entrance;
        case TextAnimKind::Arc: return ui::Icon::ArcText;
        case TextAnimKind::Wiggle: return ui::Icon::Wiggle;
        case TextAnimKind::Wave: return ui::Icon::Wave;
        case TextAnimKind::Scatter: return ui::Icon::Scatter;
        case TextAnimKind::Range: return ui::Icon::Range;
        case TextAnimKind::Typewriter: return ui::Icon::Typewriter;
        case TextAnimKind::Delay: break;
    }
    return ui::Icon::Delay;
}

namespace {

// 追加のメニューに出す 1 行の説明 (くわしくは text_anim_kind_help)
const char* text_anim_kind_note(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return "1 文字ずつ出す・消す動き";
        case TextAnimKind::Arc: return "弧や輪に沿って並べる";
        case TextAnimKind::Wiggle: return "1 文字ずつばらばらに揺らす";
        case TextAnimKind::Wave: return "揺れを文字の順に伝える";
        case TextAnimKind::Scatter: return "文字ごとにランダムにずらす";
        case TextAnimKind::Range: return "一部の文字だけを変形する";
        case TextAnimKind::Typewriter: return "1 文字ずつぱっと出す";
        case TextAnimKind::Delay: break;
    }
    return "キーの動きを 1 文字ずつ遅らせる";
}

const char* text_anim_kind_help(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance:
            return "始まりから長さの間に、1 文字ずつ「変形した状態 → 元の位置」(登場) か「元の位置 → 変形した状態」(退場) へ動かす";
        case TextAnimKind::Arc: return "文字を 3 次元の弧 (円) に沿って並べる。曲げ・向き・送りにキーを打てる";
        case TextAnimKind::Wiggle: return "文字を 1 つずつばらばらに、なめらかに揺らす。揺れ幅にキーを打って強弱を付けられる";
        case TextAnimKind::Wave: return "揺れが文字の順に伝わる波。揺れ幅・揺れ / 秒・波長にキーを打てる";
        case TextAnimKind::Scatter:
            return "文字ごとにランダムにずらす。幅にキーを打って 0 へ戻すと、ばらばらの所から集まる";
        case TextAnimKind::Range:
            return "始まり〜終わりの文字だけに変形をかける。オフセットにキーを打つと、変形が文字の上を流れる";
        case TextAnimKind::Typewriter: return "始まりから 1 文字ずつ出す (退場なら 1 文字ずつ消す)";
        case TextAnimKind::Delay: break;
    }
    return "位置・回転などにキーを打って作った動きを、1 文字ずつ遅らせて同じように動かす";
}

// カードの中の項目。def: 種類ごとの初めの値 (右クリックで戻す値)。pieces: 文字分解 (M2-84) がオンの文字
void text_anim_rows(TextAnimator& a, const TextAnimator& def, bool pieces) {
    static const char* const kUnits[] = {"文字", "文字 (空白を除く)", "単語", "行", "全体"};
    static const char* const kOrders[] = {"先頭から", "末尾から", "ランダム", "中央から", "外側から"};
    static const char* const kDirections[] = {"登場", "退場"};
    static const char* const kRangeShapes[] = {"四角", "上り", "下り", "三角", "丸", "なめらか"};
    const bool entrance = a.kind == TextAnimKind::Entrance;
    const bool arc = a.kind == TextAnimKind::Arc;
    const bool wiggle = a.kind == TextAnimKind::Wiggle;
    // 単位。文字分解がオンなら、パーツに分けずに動かすかも選ぶ (文字ごとの動きと、パーツごとの動きを重ねられる)
    const auto unit_row = [&](const char* help) {
        combo_enum("単位", help, &a.unit, kUnits, 5);
        if (pieces && text3d::letter_unit(a.unit)) {
            check("文字のまとまり", "文字分解がオンでも、この動きはパーツに分けず、文字のまとまりで動かします。パーツごとの動きと重ねられます", &a.by_letter);
        }
    };
    const ui::Num move_num{0.5f, 0.0f, 0.0f, "%.1f"};
    const ui::Num angle_num{0.5f, 0.0f, 0.0f, "%.1f", "°"};
    if (arc) {
        num_key("曲げ", "文字列の幅を何度の弧にするか。0 でまっすぐ、360 で 1 周 (輪)。負で逆へ曲がる", &a.bend,
                {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend, a.id + ".bend");
        num_key("曲げる向き", "0 = 両端が奥へ (円柱の外側)、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ", &a.bend_direction,
                {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend_direction, a.id + ".bend_direction");
        num_key("送り", "文字を弧に沿って送る (輪にしたときに回す)", &a.arc_rotate, {0.5f, -36000.0f, 36000.0f, "%.1f", "°"},
                def.arc_rotate, a.id + ".arc_rotate");
        check("向きを合わせる", "文字の向きを弧に合わせる", &a.arc_align);
        vec3_key("中心", "弧の曲がらない所 (文字列の中心) をずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
        return;
    }
    if (wiggle) {
        unit_row("1 つとして動かすまとまり");
        int_num("乱数", "揺れ方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
        num_key("揺れ / 秒", "1 秒に何回揺れるか", &a.wiggle_speed, ui::Num{0.02f, 0.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f), def.wiggle_speed,
                a.id + ".wiggle_speed");
        num_key("そろい具合", "0% で文字ごとにばらばら、100% で全部の文字が同じ揺れ", &a.wiggle_correlation,
                {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.wiggle_correlation, a.id + ".wiggle_correlation");
        ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
        vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
        vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
        num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                a.id + ".wiggle_scale");
        vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
        return;
    }
    // 順番 (と、ランダムなら乱数)
    const auto order_row = [&](const char* help) {
        combo_enum("順番", help, &a.order, kOrders, 5);
        if (a.order == text3d::AnimOrder::Random) {
            int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
        }
    };
    if (a.kind == TextAnimKind::Wave) {
        unit_row("1 つとして動かすまとまり");
        order_row("どこから波が伝わるか");
        num_key("揺れ / 秒", "1 秒に何回揺れるか。負で波が逆へ進む", &a.wiggle_speed, ui::Num{0.02f, -100.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f),
                def.wiggle_speed, a.id + ".wiggle_speed");
        num_key("波長", "1 つの波が何単位 (文字・単語など) 分か。0 で全部が同じに揺れる", &a.wave_length,
                ui::Num{0.05f, 0.0f, 1000.0f, "%.2f"}.use(0.0f, 20.0f), def.wave_length, a.id + ".wave_length");
        ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
        vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
        vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
        num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                a.id + ".wiggle_scale");
        vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
        return;
    }
    if (a.kind == TextAnimKind::Scatter) {
        unit_row("1 つとして動かすまとまり");
        int_num("乱数", "ずらし方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
        ui::note("下の値はばらつきの幅です (0 の欄はずらしません)");
        vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
        vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
        num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                a.id + ".wiggle_scale");
        num_key("不透明度", "文字ごとに 100% からこの値まで下げる", &a.scatter_opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                def.scatter_opacity, a.id + ".scatter_opacity");
        vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
        return;
    }
    if (a.kind == TextAnimKind::Typewriter) {
        unit_row("1 つとして出すまとまり");
        order_row("どこから出すか");
        combo_enum("向き", "登場: 1 つずつ出す。退場: 1 つずつ消す", &a.direction, kDirections, 2);
        num_key("始まり", "1 つ目が出る時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start,
                a.id + ".start");
        num_key("速さ", "1 秒に出す文字 (単位) の数", &a.type_speed, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "/秒"}.use(0.0f, 30.0f), def.type_speed,
                a.id + ".type_speed");
        num("フェード", "1 つが出きるまでの時間。0 でぱっと出る", &a.type_fade, {0.005f, 0.0f, 10.0f, "%.2f", "秒"},
            def.type_fade);
        return;
    }
    if (a.kind == TextAnimKind::Range) {
        unit_row("1 つとして動かすまとまり");
        order_row("並べる順。範囲の 0% がこの順の先頭");
        num_key("始まり", "範囲の始まり。0% = 先頭、100% = 最後", &a.range_start, ui::Num{0.2f, -1000.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f),
                def.range_start, a.id + ".range_start");
        num_key("終わり", "範囲の終わり", &a.range_end, ui::Num{0.2f, -1000.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.range_end,
                a.id + ".range_end");
        num_key("オフセット", "始まりと終わりを一緒にずらす。キーを打つと範囲が文字の上を流れる", &a.range_offset,
                {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.range_offset, a.id + ".range_offset");
        combo_enum("形", "範囲の中のかかり方。四角は一様、上り・下りは端へ向けて強く、三角・丸・なめらかは真ん中が一番強い",
                   &a.range_shape, kRangeShapes, text3d::kRangeShapeCount);
        ui::note("下の値は範囲の中の変形です");
    } else {
        unit_row("1 つとして動かすまとまり");
        combo_enum("順番", "どこから動き始めるか", &a.order, kOrders, 5);
        if (a.order == text3d::AnimOrder::Random) {
            int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
        }
    }
    if (entrance) {
        combo_enum("向き", "登場: 変形した状態から元の位置へ。退場: 元の位置から変形した状態へ", &a.direction, kDirections, 2);
        num_key("始まり", "動き始める時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start, a.id + ".start");
        num_key("長さ", "全部の文字が動き終わるまでの時間", &a.duration, {0.01f, 0.0f, 10000.0f, "%.2f", "秒"}, def.duration,
                a.id + ".duration");
        num_key("重なり", "100% で全部同時、0% で前の文字が終わってから次", &a.overlap, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                def.overlap, a.id + ".overlap");
        ui::prop_row("カーブ", "1 文字ずつのイージング。ダイアログの文字アニメの「カーブ」と同じもの");
        if (ui::begin_combo("##ease", ease_label(a.curve.ease))) {
            const bool c = ease_menu_items(a.curve.ease, kHoldAnimHelp);
            if (c && has_curve_shape(a.curve.ease)) open_curve_for_anim(a.id);
            track(c);
            ui::end_combo();
        }
        if (has_curve_shape(a.curve.ease)) check("反転", "イージングを前後に裏返す", &a.curve.reverse);
        if (curve_window_button(a.curve.ease)) open_curve_for_anim(a.id);
        ui::note(a.direction == text3d::AnimDirection::In ? "下の値は動き始めの状態です (そこから元の位置へ)"
                                                          : "下の値は動き終わりの状態です (元の位置から)");
    } else if (a.kind == TextAnimKind::Delay) {
        num_key("ディレイ", "1 文字ごとの遅れ。2 文字目はこの秒数、3 文字目は 2 倍遅れて同じ動きをする", &a.delay,
                {0.002f, -10.0f, 10.0f, "%.3f", "秒"}, def.delay, a.id + ".delay");
        ui::note("下の値にキーを打って動きを作ります (1 文字目の動き)");
    }
    vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
    vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
    num_key("拡大率", nullptr, &a.scale, ui::Num{0.5f, 0.0f, 10000.0f, "%.1f", "%"}.use(0.0f, 200.0f), def.scale, a.id + ".scale");
    num_key("不透明度", nullptr, &a.opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.opacity, a.id + ".opacity");
    vec3_key("中心", "回転・拡大の中心を、文字の中心 (単位が「全体」なら文字列の中心) からずらす", &a.pivot, move_num,
             def.pivot, a.id + ".pivot");
}

}  // namespace

// 右の設定の「追加」のメニュー (文字 text の一番下に足す)
void add_text_anim_menu(const Object& text) {
    // 並び (出す・消す → 一部だけ → 揺らす → 並べる)
    static const TextAnimKind kKinds[] = {TextAnimKind::Entrance, TextAnimKind::Typewriter, TextAnimKind::Delay,
                                          TextAnimKind::Range,    TextAnimKind::Wave,       TextAnimKind::Wiggle,
                                          TextAnimKind::Scatter,  TextAnimKind::Arc};
    for (const TextAnimKind kind : kKinds) {
        const char* name = text_anim_kind_label(kind);
        if (!ui::menu_entry(name, {text_anim_icon(kind), ui::color::kind_solid_icon, name, text_anim_kind_note(kind), text_anim_kind_help(kind)})) continue;
        TextAnimator a = make_text_animator(kind, make_unique_id(g.eval, "textanim"));
        a.object = text.id;
        if (kind == TextAnimKind::Entrance || kind == TextAnimKind::Typewriter) a.start = static_cast<float>(snap_time(g.time));
        g.picked_anim = a.id;  // 足したものを選び、開いて見せる
        g.anim_reveal = true;
        g.eval.text_animators.push_back(std::move(a));
        track(true);
    }
}

void draw_text_anim_cards(const Object& text) {
    std::vector<TextAnimator>& list = g.eval.text_animators;
    const std::vector<std::size_t> own = text_animators_of(g.eval, text.id);  // カードの番号 → 一覧の番号
    if (own.empty()) {
        ui::note("まだありません。右上の「追加」から、1 文字ずつの動きを好きな順に重ねます。");
        return;
    }
    // 種類ごとの初めの値。TextAnimKind の番号の順
    static const std::vector<TextAnimator> kDefs = [] {
        std::vector<TextAnimator> v;
        for (int k = 0; k < kTextAnimKindCount; ++k) v.push_back(make_text_animator(static_cast<TextAnimKind>(k), {}));
        return v;
    }();
    std::vector<StackCard> cards;
    for (const std::size_t i : own) {
        const TextAnimator& a = list[i];
        cards.push_back({a.id, text_anim_name(g.eval, i), {}, text_anim_icon(a.kind), ui::color::kind_solid_icon, a.enabled,
                         "オフにすると、この文字アニメをかけません", "この文字アニメとそのキーを消します"});
    }
    CardStack stack;
    stack.drag_type = "scene3d_text_anim";
    stack.owner = text.id;
    stack.picked = &g.picked_anim;
    stack.reveal = std::exchange(g.anim_reveal, false);  // 足した・タイムラインの文字アニメの行が押された
    stack.locked = is_locked(g.eval, text);
    stack.blocked = [](std::size_t, std::size_t) -> const char* { return nullptr; };  // どの順にも置ける
    stack.rows = [&](std::size_t i) {
        TextAnimator& a = list[own[i]];
        text_anim_rows(a, kDefs[static_cast<std::size_t>(std::clamp(static_cast<int>(a.kind), 0, kTextAnimKindCount - 1))], text.pieces.enabled);
    };
    const CardEdit e = draw_cards(stack, cards);
    if (e.what == CardEdit::What::None) return;
    if (e.what == CardEdit::What::Toggle) list[own[e.at]].enabled = !list[own[e.at]].enabled;
    if (e.what == CardEdit::What::Move) move_text_animator(g.eval, text.id, e.at, e.to);
    if (e.what == CardEdit::What::Remove) list.erase(list.begin() + static_cast<std::ptrdiff_t>(own[e.at]));
    track(true);
}

}  // namespace scene3d::plugin::editor
