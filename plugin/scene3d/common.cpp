#include "common.hpp"

#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <utility>
#include <vector>

namespace scene3d::plugin {

namespace {
LOG_HANDLE* g_logger = nullptr;
}

void set_logger(LOG_HANDLE* logger) { g_logger = logger; }

void log_info(const std::wstring& message) {
    if (g_logger && g_logger->info) g_logger->info(g_logger, message.c_str());
}

void log_warn(const std::wstring& message) {
    if (g_logger && g_logger->warn) g_logger->warn(g_logger, message.c_str());
}

std::string to_utf8(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring from_utf8(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool read_file_bytes(const std::wstring& path, std::string& out) {
    out.clear();
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < (256LL << 20);  // シーンファイルは 256MB まで
    if (ok) {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        ok = size.QuadPart == 0 || (ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) &&
                                    read == out.size());
    }
    CloseHandle(f);
    if (!ok) out.clear();
    return ok;
}

bool write_file_atomic(const std::wstring& path, std::string_view bytes) {
    const std::wstring tmp = path + L".tmp";
    const HANDLE f =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok =
        bytes.empty() || (WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                          written == bytes.size());
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool file_stamp(const std::wstring& path, unsigned long long& write_time, unsigned long long& size) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    write_time = (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                 data.ftLastWriteTime.dwLowDateTime;
    size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return true;
}

std::wstring user_file(const std::wstring& name) {
    wchar_t dir[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    const std::wstring folder = std::wstring(dir) + L"\\scene3d";
    CreateDirectoryW(folder.c_str(), nullptr);  // もうあるときの失敗は構わない
    return folder + L"\\" + name;
}

std::wstring user_folder(const std::wstring& name) {
    const std::wstring path = user_file(name);
    if (!path.empty()) CreateDirectoryW(path.c_str(), nullptr);  // もうあるときの失敗は構わない
    return path;
}

bool recycle_file(const std::wstring& path) {
    std::wstring from = path;
    from.push_back(L'\0');  // 一覧の終わり (\0 を 2 つ) にする
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool open_folder(const std::wstring& path) {
    const HINSTANCE r = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

std::wstring directory_of(const std::wstring& path) {
    const std::size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

std::wstring file_name_of(const std::wstring& path) {
    const std::size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring resolve_path(const std::wstring& base_dir, const std::wstring& path) {
    if (path.empty()) return path;
    const bool absolute = (path.size() >= 2 && path[1] == L':') || path[0] == L'\\' || path[0] == L'/';
    if (absolute || base_dir.empty()) return path;
    return base_dir + L"\\" + path;
}

std::wstring normalize_path_key(const std::wstring& path) {
    if (path.empty()) return path;
    std::wstring full = path;
    const DWORD n = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (n > 0) {
        std::vector<wchar_t> buf(n + 1);
        if (GetFullPathNameW(path.c_str(), n + 1, buf.data(), nullptr) > 0) full = buf.data();
    }
    for (wchar_t& c : full) {
        c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    }
    return full;
}

bool choose_save_path(HWND owner, const std::wstring& title, const std::wstring& default_dir,
                      const std::wstring& default_name, std::wstring& out) {
    wchar_t buf[MAX_PATH * 4] = {};
    for (std::size_t i = 0; i < default_name.size() && i + 1 < std::size(buf); ++i) buf[i] = default_name[i];
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = kSceneFileFilter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrInitialDir = default_dir.empty() ? nullptr : default_dir.c_str();
    ofn.lpstrDefExt = kSceneExtension;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    out = buf;
    return true;
}

bool choose_open_path(HWND owner, const std::wstring& title, const wchar_t* filter, std::wstring& out) {
    wchar_t buf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    out = buf;
    return true;
}

bool choose_open_paths(HWND owner, const std::wstring& title, const wchar_t* filter, std::vector<std::wstring>& out) {
    std::vector<wchar_t> buf(1u << 16, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return false;
    // 1 つなら絶対パス。2 つ以上なら「フォルダ\0名前\0名前\0\0」
    out.clear();
    const std::wstring first = buf.data();
    for (const wchar_t* p = buf.data() + first.size() + 1; *p; p += std::wcslen(p) + 1) {
        out.push_back(first + (first.back() == L'\\' ? L"" : L"\\") + p);
    }
    if (out.empty()) out.push_back(first);
    return true;
}

bool choose_folder(HWND owner, const std::wstring& title, std::wstring& out) {
    using Microsoft::WRL::ComPtr;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool ok = false;
    {
        ComPtr<IFileOpenDialog> dialog;
        ComPtr<IShellItem> item;
        DWORD options = 0;
        PWSTR path = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) &&
            SUCCEEDED(dialog->GetOptions(&options)) &&
            SUCCEEDED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR)) &&
            SUCCEEDED(dialog->SetTitle(title.c_str())) && SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResult(&item)) &&
            SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            out = path;
            CoTaskMemFree(path);
            ok = true;
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

std::vector<std::wstring> list_files(const std::wstring& directory, int depth, std::size_t limit) {
    std::vector<std::wstring> out;
    std::vector<std::pair<std::wstring, int>> folders{{directory, 0}};
    for (std::size_t i = 0; i < folders.size() && out.size() < limit; ++i) {
        const auto [folder, level] = folders[i];
        const std::wstring base = folder.empty() || folder.back() == L'\\' ? folder : folder + L"\\";
        WIN32_FIND_DATAW fd{};
        const HANDLE h = FindFirstFileW((base + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                // リンクは輪になることがあるのでたどらない
                if (level < depth && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) folders.emplace_back(base + name, level + 1);
            } else {
                out.push_back(base + name);
            }
        } while (out.size() < limit && FindNextFileW(h, &fd));
        FindClose(h);
    }
    return out;
}

}  // namespace scene3d::plugin
