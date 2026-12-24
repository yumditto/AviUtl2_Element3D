#pragma once
// 3Dシーン M1-6: 透過した面の後ろの物を、屈折させて見せる (docs/m1-material-design.md 4.10)
//
// 厚みのある透過の質感 (refracts_scene) は、そこまでに描いた絵の写しを、光が形を抜ける点の画面の位置で読む
// (KHR_materials_volume を画面の絵で描く、よくある方法)。D3D11 には依存しない。
// scene.hlsl の scene_behind はここの式を写したもの。式を変えるときは両方をそろえる。
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/mesh.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// 後ろの物を屈折させて見せる質感か (透過・透けて見える割合・厚みがどれも 0 でなく、金属でない)
bool refracts_scene(const PbrMaterial& m);
// 光が中を通る質感か (透過が 0 でなく、金属でない)。M2-35 のクリスタルの光線は、これに当たる物の中をたどる
bool light_passes(const PbrMaterial& m);

// 光が形を抜ける点: 面の点 p から、屈折した向き (refracted_direction) へ厚みだけ進んだ所
Vec3 refraction_exit(const PbrMaterial& m, Vec3 p, Vec3 n, Vec3 v, float channel_ior);

// 写しを読むミップの段 (粗いほどぼける。屈折率 1 ならぼけない)。width: 写しの幅 (px)。
// 厚みが薄い間 (kVolumeFull まで) は弱める (厚み 0 = まっすぐくっきり透ける、とつながるように)
float refraction_level(const PbrMaterial& m, float width);

// 画面の範囲 (クリップ座標 ÷ w。-1〜1 が画面)
struct ScreenRect {
    Vec2 lo{0.0f, 0.0f}, hi{0.0f, 0.0f};
};
// 外接直方体 (ワールド) を reach だけ広げたものが写る範囲。視点の後ろにかかるときは画面全体
ScreenRect screen_rect(const Mat4& view_proj, const Bounds& bounds, float reach);
bool overlaps(const ScreenRect& a, const ScreenRect& b);

// 写しを取り直す所を決める。写しの後に描いた範囲を覚え、それが読む範囲に重なるときだけ取り直す
// (ガラスが何個並んでいても、重ならなければ写しは 1 回)
class SceneCopyTracker {
public:
    void drawn(const ScreenRect& r) { dirty_.push_back(r); }
    // この範囲を読む前に写しを取るべきか。true なら取ったものとする
    bool needs_copy(const ScreenRect& read);

private:
    bool copied_ = false;
    std::vector<ScreenRect> dirty_;
};

}  // namespace text3d
