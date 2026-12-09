#include "text3d/letter_material.hpp"

#include <algorithm>

namespace text3d {

bool is_letter_space(char32_t c) {
    return c == U' ' || c == U'\t' || c == U'\n' || c == U'\r' || c == U'　';
}

namespace {

// 全角数字も半角に
int digit_value(char32_t c) {
    if (c >= U'0' && c <= U'9') return static_cast<int>(c - U'0');
    if (c >= U'０' && c <= U'９') return static_cast<int>(c - U'０');
    return -1;
}

bool is_range_mark(char32_t c) {
    return c == U'-' || c == U'〜' || c == U'～' || c == U'ー' || c == U'－' || c == U'~';
}

}  // namespace

std::vector<std::array<int, 2>> parse_letter_positions(std::u32string_view spec) {
    std::vector<std::array<int, 2>> out;
    std::size_t i = 0;
    const auto read_number = [&](int& value) {
        bool any = false;
        value = 0;
        while (i < spec.size() && digit_value(spec[i]) >= 0) {
            value = std::min(value * 10 + digit_value(spec[i]), 1000000);
            any = true;
            ++i;
        }
        return any;
    };
    while (i < spec.size()) {
        int a = 0;
        if (!read_number(a)) {
            ++i;  // 区切りや読めない文字
            continue;
        }
        int b = a;
        if (i < spec.size() && is_range_mark(spec[i])) {
            ++i;
            int c = 0;
            if (read_number(c)) b = c;
        }
        if (b < a) std::swap(a, b);
        if (b >= 1) out.push_back({std::max(a, 1), b});
    }
    return out;
}

std::vector<std::uint8_t> letter_material_ids(std::u32string_view text, const LetterMaterials& letters) {
    const std::size_t n = std::min(text.size(), kMaxLetterMaterialLetters);
    std::vector<std::uint8_t> ids(n, 0);
    for (int k = 0; k < kMaxLetterMaterials; ++k) {
        const LetterMaterial& lm = letters[static_cast<std::size_t>(k)];
        const auto id = static_cast<std::uint8_t>(k + 1);
        if (lm.select == LetterSelect::Characters) {
            for (std::size_t i = 0; i < n; ++i) {
                const char32_t c = text[i];
                if (!is_letter_space(c) && lm.spec.find(c) != std::u32string::npos) ids[i] = id;
            }
        } else if (lm.select == LetterSelect::Positions) {
            const auto ranges = parse_letter_positions(lm.spec);
            int ordinal = 0;  // 何文字目 (空白を数えない)
            for (std::size_t i = 0; i < n; ++i) {
                if (is_letter_space(text[i])) continue;
                ++ordinal;
                for (const auto& r : ranges) {
                    if (ordinal >= r[0] && ordinal <= r[1]) {
                        ids[i] = id;
                        break;
                    }
                }
            }
        }
    }
    return ids;
}

int letter_material_id(const std::vector<std::uint8_t>& ids, FaceId face, std::uint32_t letter) {
    if (face.layer != 0 || letter >= ids.size()) return 0;
    return ids[letter];
}

const PbrMaterial& letter_mesh_material(const MeshMaterials& m, const LetterMaterials& letters,
                                        const std::vector<std::uint8_t>& ids, FaceId face, std::uint32_t letter) {
    const int id = letter_material_id(ids, face, letter);
    if (id >= 1 && id <= kMaxLetterMaterials) return face_material(letters[static_cast<std::size_t>(id - 1)].materials, face);
    return mesh_material(m, face);
}

}  // namespace text3d
