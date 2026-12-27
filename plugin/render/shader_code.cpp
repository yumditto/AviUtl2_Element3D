#include "shader_code.hpp"

#include <windows.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <list>
#include <string_view>
#include <vector>

#include "render_shaders.hpp"
#include "shader_table.hpp"

extern "C" IMAGE_DOS_HEADER __ImageBase;  // このコードの入っている .aux2 / .exe の先頭 (リソースを探す所)

using Microsoft::WRL::ComPtr;

namespace text3d::win {

namespace {

constexpr wchar_t kEnvName[] = L"SCENE3D_RUNTIME_SHADERS";
constexpr wchar_t kResourceType[] = L"SCENE3D_SHADER";

std::atomic<int> g_loaded{0}, g_compiled{0}, g_unlisted{0};

struct Bytes {
    const void* data = nullptr;
    std::size_t size = 0;
};

Bytes find_resource(int id) {
    const auto module = reinterpret_cast<HMODULE>(&__ImageBase);
    const HRSRC info = FindResourceW(module, MAKEINTRESOURCEW(id), kResourceType);
    const HGLOBAL handle = info ? LoadResource(module, info) : nullptr;
    const void* data = handle ? LockResource(handle) : nullptr;
    return data ? Bytes{data, SizeofResource(module, info)} : Bytes{};
}

// どこから用意するか。プロセスの初めに 1 回だけ決める
struct Source {
    bool built_in = false;
    std::filesystem::path folder;  // 空でなければ、ここの .hlsl を読む
    std::wstring note;
};

std::wstring env_value() {
    const DWORD size = GetEnvironmentVariableW(kEnvName, nullptr, 0);  // 終わりの 0 も入れた長さ
    if (size == 0) return {};
    std::wstring s(size, L'\0');
    s.resize(GetEnvironmentVariableW(kEnvName, s.data(), size));
    // コマンドプロンプトの set A=1 && … は後ろに空白が、set A="…" は " が入る
    constexpr wchar_t kTrim[] = L" \"";
    s.erase(0, std::min(s.find_first_not_of(kTrim), s.size()));
    s.erase(s.find_last_not_of(kTrim) + 1);
    return s;
}

Source decide_source() {
    Source s;
    if constexpr (shaders::kBuiltIn) {
        std::size_t bytes = 0;
        for (const ShaderVariant& v : shaders::kVariants) bytes += find_resource(v.id).size;
        wchar_t buf[120];
        std::swprintf(buf, std::size(buf), L"ビルド時に作ったものを使います (%zu 個、%.1f MB)", std::size(shaders::kVariants),
                      static_cast<double>(bytes) / 1048576.0);
        s.built_in = true;
        s.note = buf;
    } else {
        s.note = L"実行時にコンパイルします (fxc の無い環境で作ったビルド)";
    }
    const std::wstring env = env_value();
    if (env.empty() || env == L"0") return s;
    if (env != L"1") {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::path(env) / L"scene.hlsl", ec)) {
            s.note += L"。" + std::wstring(kEnvName) + L" のフォルダに scene.hlsl がありません: " + env;
            return s;
        }
        s.folder = env;
    }
    s.built_in = false;
    s.note = L"実行時にコンパイルします (環境変数 " + std::wstring(kEnvName) + L"=" + env + L")";
    return s;
}

const Source& source() {
    static const Source s = decide_source();
    return s;
}

bool read_source(std::string_view name, std::string& out) {
    if (!source().folder.empty()) {
        std::ifstream f(source().folder / (std::string(name) + ".hlsl"), std::ios::binary);
        if (!f) return false;
        out.assign(std::istreambuf_iterator<char>(f), {});
        return true;
    }
    for (const shaders::File& file : shaders::kFiles) {
        if (file.name == name) {
            out = *file.text;
            return true;
        }
    }
    return false;
}

// #include "texture_maps.hlsl" など
class ShaderInclude final : public ID3DInclude {
public:
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override {
        std::string_view file = name;
        if (!file.ends_with(".hlsl")) return E_FAIL;
        file.remove_suffix(5);
        std::string text;
        if (!read_source(file, text)) return E_FAIL;
        texts_.push_back(std::move(text));
        *data = texts_.back().data();
        *bytes = static_cast<UINT>(texts_.back().size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID) override { return S_OK; }

private:
    std::list<std::string> texts_;  // コンパイルが終わるまで持つ
};

std::wstring widen(std::string_view s) { return std::wstring(s.begin(), s.end()); }

bool compile(const char* file, const char* entry, const char* target, const D3D_SHADER_MACRO* defines, ComPtr<ID3DBlob>& out,
             std::wstring& error) {
    std::string text;
    const std::string name = std::string(file) + ".hlsl";
    if (!read_source(file, text)) {
        error = L"シェーダのソースを読めません: " + widen(name);
        return false;
    }
    ShaderInclude include;
    ComPtr<ID3DBlob> log;
    const HRESULT hr = D3DCompile(text.data(), text.size(), name.c_str(), defines, &include, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &log);
    if (SUCCEEDED(hr)) return true;
    wchar_t buf[80];
    std::swprintf(buf, std::size(buf), L"シェーダのコンパイルに失敗 (hr=0x%08lX)", static_cast<unsigned long>(hr));
    error = buf;
    if (log) {
        const auto* s = static_cast<const char*>(log->GetBufferPointer());
        std::string message(s, strnlen(s, log->GetBufferSize()));
        // コンパイラはファイルの名前の前に今のフォルダを付ける (そこには無いので、まぎらわしい)。名前だけにする
        if (const std::size_t at = message.find(name); at != std::string::npos) {
            const std::size_t line = message.rfind('\n', at) + 1;  // 無ければ npos + 1 = 0
            const std::string folder = message.substr(line, at - line);
            for (std::size_t i = 0; !folder.empty() && (i = message.find(folder + name, i)) != std::string::npos;) message.erase(i, folder.size());
        }
        error += L": " + widen(message);
    }
    return false;
}

const ShaderVariant* find_variant(std::string_view file, std::string_view entry, std::string_view target, std::string_view defines) {
    const auto it = std::find_if(std::begin(shaders::kVariants), std::end(shaders::kVariants), [&](const ShaderVariant& v) {
        return v.file == file && v.entry == entry && v.target == target && v.defines == defines;
    });
    return it == std::end(shaders::kVariants) ? nullptr : it;
}

}  // namespace

bool load_shader(const char* file, const char* entry, const char* target, ComPtr<ID3DBlob>& out, std::wstring& error,
                 const D3D_SHADER_MACRO* defines) {
    std::string joined;
    for (const D3D_SHADER_MACRO* d = defines; d && d->Name; ++d) {
        if (!joined.empty()) joined += ' ';
        joined += std::string(d->Name) + "=" + d->Definition;
    }
    const ShaderVariant* variant = find_variant(file, entry, target, joined);
    if (variant && source().built_in) {
        out = built_shader(*variant);
        if (out) {
            ++g_loaded;
            return true;
        }
    }
    // ビルド時のものを使うはずなのにここへ来たら、入れ忘れ。絵は出るように、今までどおりコンパイルする
    if (!variant) ++g_unlisted;
    ++g_compiled;
    return compile(file, entry, target, defines, out, error);
}

ShaderCodeStatus shader_code_status() { return {source().built_in, source().note, g_loaded, g_compiled, g_unlisted}; }

std::span<const ShaderVariant> shader_variants() { return shaders::kVariants; }

ComPtr<ID3DBlob> built_shader(const ShaderVariant& variant) {
    const Bytes bytes = find_resource(variant.id);
    ComPtr<ID3DBlob> blob;
    if (!bytes.data || FAILED(D3DCreateBlob(bytes.size, &blob))) return nullptr;
    std::memcpy(blob->GetBufferPointer(), bytes.data, bytes.size);
    return blob;
}

bool compile_shader(const ShaderVariant& variant, ComPtr<ID3DBlob>& out, std::wstring& error) {
    std::list<std::string> texts;
    std::vector<D3D_SHADER_MACRO> macros;
    for (std::string_view rest = variant.defines; !rest.empty();) {
        const std::string_view one = rest.substr(0, rest.find(' '));
        rest.remove_prefix(std::min(one.size() + 1, rest.size()));
        const std::size_t eq = one.find('=');
        const char* name = texts.emplace_back(one.substr(0, eq)).c_str();
        macros.push_back({name, texts.emplace_back(one.substr(eq + 1)).c_str()});
    }
    macros.push_back({nullptr, nullptr});
    return compile(variant.file, variant.entry, variant.target, macros.data(), out, error);
}

}  // namespace text3d::win
