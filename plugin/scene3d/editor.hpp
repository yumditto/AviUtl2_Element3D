#pragma once
// 3Dシーン プラグイン: ウィンドウ「3Dシーン エディタ」
//
// 選択中の「3Dシーン」オブジェクトのシーンファイルを開いて編集する。画面は Dear ImGui (自前の D3D11 デバイス)。
//   - 左: シーンの中身の一覧 (オブジェクト・質感・カメラ・環境・設定)
//   - 中: 視点 (シーンのカメラから見た出力と同じ写り方)。左ドラッグで回り込み、右・中ドラッグで平行移動、
//         ホイールで近づく・離れる、Ctrl + 左ドラッグで選択中のオブジェクトを動かす
//   - 右: 選択中のものの設定
// 値を変え終わる (ドラッグを離す・入力欄から出る) たびに、シーンファイルへ保存し、元に戻すの履歴に積み、
// 本体のオブジェクトの「内部データ」を書き換えて本体に描き直させる。
// 形を変える値をドラッグしている間は、エディタの中だけ粗い形で描き、離したら本番の形に作り直す。
#include "aviutl2_sdk.hpp"

namespace scene3d::plugin {

void editor_create(HOST_APP_TABLE* host);
void editor_on_event(EVENT_TYPE type);
void editor_shutdown();

}  // namespace scene3d::plugin
