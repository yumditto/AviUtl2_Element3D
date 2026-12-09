#include "common.hpp"

#include <commdlg.h>

#include <algorithm>
#include <cwctype>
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

}  // namespace scene3d::plugin
