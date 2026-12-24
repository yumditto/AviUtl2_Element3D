// glTF・GLB に埋め込まれた画像の取り出し (M1-9)。JSON だけを cgltf で読み、画像の範囲をファイルから直接読む
#include "scene3d/model_image.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <cgltf.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string_view>

#include "model_internal.hpp"

namespace scene3d {

namespace {

constexpr std::uint64_t kMaxImageBytes = std::uint64_t{1} << 30;
constexpr std::uint32_t kGlbMagic = 0x46546C67u;  // "glTF"
constexpr std::uint32_t kGlbJson = 0x4E4F534Au;   // "JSON"
constexpr std::uint32_t kGlbBin = 0x004E4942u;    // "BIN\0"

std::uint32_t u32(const char* p) {
    std::array<unsigned char, 4> b{};
    std::memcpy(b.data(), p, 4);
    return b[0] | (std::uint32_t{b[1]} << 8) | (std::uint32_t{b[2]} << 16) | (std::uint32_t{b[3]} << 24);
}

std::uint64_t file_size(std::ifstream& in) {
    in.clear();
    in.seekg(0, std::ios::end);
    const std::streamoff n = in.tellg();
    return n > 0 ? static_cast<std::uint64_t>(n) : 0;
}

template <class Bytes>
bool read_range(std::ifstream& in, std::uint64_t offset, std::uint64_t size, Bytes& out) {
    const std::uint64_t total = file_size(in);
    if (size == 0 || size > kMaxImageBytes || offset > total || size > total - offset) return false;
    out.resize(static_cast<std::size_t>(size));
    in.seekg(static_cast<std::streamoff>(offset));
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)));
}

// "data:image/png;base64,..." の中身
bool decode_data_uri(std::string_view uri, std::vector<std::uint8_t>& out) {
    const std::size_t comma = uri.find(',');
    if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64")) return false;
    std::string_view text = uri.substr(comma + 1);
    while (!text.empty() && text.back() == '=') text.remove_suffix(1);
    const std::size_t size = text.size() * 3 / 4;
    if (size == 0 || size > kMaxImageBytes) return false;
    const cgltf_options options{};
    void* data = nullptr;
    if (cgltf_load_buffer_base64(&options, size, text.data(), &data) != cgltf_result_success) return false;
    const auto* p = static_cast<const std::uint8_t*>(data);
    out.assign(p, p + size);
    std::free(data);
    return true;
}

// 開いたファイルの JSON だけを読む (形のデータは読まない)
struct GltfJson {
    std::string text;  // data が指す (data より先に置く)
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data{nullptr, &cgltf_free};
    std::uint64_t bin_at = 0, bin_size = 0;  // GLB なら中のデータ (BIN) の範囲
};
bool read_json(std::ifstream& in, GltfJson& out) {
    std::uint64_t json_at = 0, json_size = file_size(in);
    std::string head;
    if (read_range(in, 0, 20, head) && u32(head.data()) == kGlbMagic) {
        json_at = 20;
        json_size = u32(head.data() + 12);
        if (u32(head.data() + 16) != kGlbJson) json_size = 0;
        std::string chunk;
        if (read_range(in, json_at + json_size, 8, chunk) && u32(chunk.data() + 4) == kGlbBin) {
            out.bin_at = json_at + json_size + 8;
            out.bin_size = u32(chunk.data());
        }
    }
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    cgltf_data* raw = nullptr;
    if (!read_range(in, json_at, json_size, out.text) ||
        cgltf_parse(&options, out.text.data(), out.text.size(), &raw) != cgltf_result_success) {
        return false;
    }
    out.data.reset(raw);
    return true;
}

}  // namespace

std::string detail::gltf_file_uri(const char* uri) {
    if (!uri || std::strncmp(uri, "data:", 5) == 0) return {};
    std::string name = uri;
    name.resize(cgltf_decode_string(name.data()));  // JSON のエスケープ (日本語の名前をこの形で書くソフトがある)
    name.resize(cgltf_decode_uri(name.data()));     // %20 など
    return name;
}

std::vector<std::string> detail::gltf_file_names(const std::string& path) {
    std::vector<std::string> out;
    std::ifstream in(detail::fs_path(path), std::ios::binary);
    GltfJson json;
    if (!in || !read_json(in, json)) return out;
    const auto add = [&](const char* uri) {
        if (std::string name = gltf_file_uri(uri); !name.empty()) out.push_back(std::move(name));
    };
    for (cgltf_size i = 0; i < json.data->buffers_count; ++i) add(json.data->buffers[i].uri);
    for (cgltf_size i = 0; i < json.data->images_count; ++i) add(json.data->images[i].uri);
    return out;
}

bool read_gltf_image(const std::string& path, int index, std::vector<std::uint8_t>& out, std::string& error) {
    std::ifstream in(detail::fs_path(path), std::ios::binary);
    if (!in) {
        error = "モデルのファイルを開けません";
        return false;
    }
    GltfJson json;
    if (!read_json(in, json)) {
        error = "モデルのファイルを読めません";
        return false;
    }
    const cgltf_data* data = json.data.get();
    if (index < 0 || static_cast<cgltf_size>(index) >= data->images_count) {
        error = "モデルにこの番号の画像がありません (質感を読み直してください)";
        return false;
    }
    const cgltf_image& image = data->images[index];
    bool ok = false;
    if (image.uri) {
        ok = decode_data_uri(image.uri, out);
    } else if (const cgltf_buffer_view* view = image.buffer_view; view && view->buffer) {
        const char* uri = view->buffer->uri;
        if (!uri) {
            ok = view->offset <= json.bin_size && view->size <= json.bin_size - view->offset &&
                 read_range(in, json.bin_at + view->offset, view->size, out);
        } else if (std::strncmp(uri, "data:", 5) == 0) {
            std::vector<std::uint8_t> all;
            ok = decode_data_uri(uri, all) && view->offset <= all.size() && view->size <= all.size() - view->offset && view->size > 0;
            if (ok) {
                const auto first = all.begin() + static_cast<std::ptrdiff_t>(view->offset);
                out.assign(first, first + static_cast<std::ptrdiff_t>(view->size));
            }
        } else {
            std::ifstream bin(detail::fs_path(detail::join_path(path, detail::gltf_file_uri(uri))), std::ios::binary);
            ok = bin && read_range(bin, view->offset, view->size, out);
        }
    }
    if (!ok) error = "モデルに埋め込まれた画像を取り出せません (壊れているか、データのファイルがありません)";
    return ok;
}

}  // namespace scene3d
