#pragma once
// 3Dシーン core: 本体 (AviUtl2) のカメラ制御の値 → シーンのカメラ
//
// 本体のカメラはスクリプトの obj.getoption("camera_param") で読める
// (x,y,z = 視点、tx,ty,tz = 注視点、rz = 傾き、ux,uy,uz = 上方向の単位ベクトル、d = 視点からスクリーンまでの距離)。
// 座標は本体のオブジェクトと同じ x右/y下/z奥 で、シーンも同じ向き・単位 (z=0 の面で 1 単位 = 1 画素) なので、
// 位置はそのまま使い、d (画素) を縦の画角に直す。
// 仮定 (実機で確かめる): 上方向 (ux,uy,uz) は画面の上を指す。傾き rz はそれとは別に視線まわりに足す
// (正で絵が時計回り。本体のオブジェクトの rz と同じ向き)。
#include "scene3d/scene.hpp"

namespace scene3d {

struct HostCamera {
    text3d::Vec3 eye{0.0f, 0.0f, -1024.0f};
    text3d::Vec3 target{0.0f, 0.0f, 0.0f};
    text3d::Vec3 up{0.0f, -1.0f, 0.0f};
    float tilt = 0.0f;              // rz (度)
    float screen_distance = 1024.0f;  // d (画素)
};

// 本体のカメラ → シーンのカメラ。host_height: 本体のシーンの高さ (d と同じ画素の単位)。
// base の id・名前・ピント・絞りは残し、位置・注視点・画角・傾きを本体の値にする。
// 値が壊れていれば (NaN・視点と注視点が同じ・d が 0 以下) base の値を使う
Camera camera_from_host(const HostCamera& host, float host_height, const Camera& base);

}  // namespace scene3d
