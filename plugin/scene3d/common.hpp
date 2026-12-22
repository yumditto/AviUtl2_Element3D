#pragma once
// 3Dシーン プラグイン: ログ・文字コード・ファイルの小さな共通部品
#include "aviutl2_sdk.hpp"

#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace scene3d::plugin {

inline constexpr wchar_t kFilterName[] = L"3Dシーン";
inline constexpr wchar_t kWindowName[] = L"3Dシーン エディタ";
inline constexpr wchar_t kVersionText[] = L"scene3d v0.1.0 (S1)";
inline constexpr wchar_t kSceneFileFilter[] = L"3Dシーン (*.t3dscene)\0*.t3dscene\0すべてのファイル (*.*)\0*.*\0";
inline constexpr wchar_t kSceneExtension[] = L"t3dscene";

void set_logger(LOG_HANDLE* logger);
void log_info(const std::wstring& message);
void log_warn(const std::wstring& message);

template <typename... Args>
std::wstring format(const wchar_t* fmt, Args... args) {
    wchar_t buf[2048];
    std::swprintf(buf, std::size(buf), fmt, args...);
    return buf;
}

std::string to_utf8(std::wstring_view s);
std::wstring from_utf8(std::string_view s);

bool read_file_bytes(const std::wstring& path, std::string& out);
// 一時ファイルに書いてから置き換える (書いている途中で落ちても元のファイルを壊さない)
bool write_file_atomic(const std::wstring& path, std::string_view bytes);
// 最終更新日時と大きさ (読み直すかどうかの判断用)。無ければ false
bool file_stamp(const std::wstring& path, unsigned long long& write_time, unsigned long long& size);

// ユーザーごとの設定のファイル (%APPDATA%\scene3d\name)。フォルダが無ければ作る。場所が分からなければ空
std::wstring user_file(const std::wstring& name);
// ユーザーごとの設定のフォルダ (%APPDATA%\scene3d\name)。無ければ作る。場所が分からなければ空
std::wstring user_folder(const std::wstring& name);
// ファイルをごみ箱へ移す (取り消したいときは Windows のごみ箱から戻せる)
bool recycle_file(const std::wstring& path);
// フォルダをエクスプローラーで開く
bool open_folder(const std::wstring& path);

// パスの扱い
std::wstring directory_of(const std::wstring& path);  // 末尾の区切りなし。無ければ空
std::wstring file_name_of(const std::wstring& path);
// base_dir からの相対パスなら絶対パスにする (絶対パスはそのまま)
std::wstring resolve_path(const std::wstring& base_dir, const std::wstring& path);
// 比べる用の正規化 (絶対パス・区切りを \ に・小文字)
std::wstring normalize_path_key(const std::wstring& path);

// 保存ダイアログ。default_dir / default_name は空でもよい。選ばれなければ false
bool choose_save_path(HWND owner, const std::wstring& title, const std::wstring& default_dir,
                      const std::wstring& default_name, std::wstring& out);
bool choose_open_path(HWND owner, const std::wstring& title, const wchar_t* filter, std::wstring& out);
// 何枚でも選べる (絶対パス)。選ばれなければ false
bool choose_open_paths(HWND owner, const std::wstring& title, const wchar_t* filter, std::vector<std::wstring>& out);
// フォルダを選ぶ窓。選ばれなければ false
bool choose_folder(HWND owner, const std::wstring& title, std::wstring& out);
// フォルダの中のファイル (絶対パス)。depth: 中のフォルダを何段まで見るか (0 = そのフォルダだけ)。limit 個で止める
std::vector<std::wstring> list_files(const std::wstring& directory, int depth, std::size_t limit);

}  // namespace scene3d::plugin
