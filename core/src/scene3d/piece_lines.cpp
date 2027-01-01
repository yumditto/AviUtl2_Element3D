#include "scene3d/piece_lines.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "scene3d/modifiers.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d {

using text3d::Vec2;

std::vector<PieceOutline> piece_outlines(const text3d::TextMesh& mesh, const text3d::PieceTable& table) {
    std::vector<PieceOutline> out;
    for (std::size_t first = 0; first < mesh.glyphs.size();) {
        // 1 文字分 (パーツに分けた形なら、続く何個か)
        const std::size_t text_index = mesh.glyphs[first].text_index;
        std::size_t last = first;
        text3d::Bounds box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        float front = 1e30f;  // 側面の始まり (面取りの外側の端。ここに輪郭がそのまま出ている)
        const auto add = [&](const text3d::TriangleList& list, bool wall) {
            for (const text3d::MeshVertex& v : list) {
                if (v.face.layer != 0) continue;  // 縁取りは数えない
                box.min = {std::min(box.min.x, v.pos.x), std::min(box.min.y, v.pos.y), std::min(box.min.z, v.pos.z)};
                box.max = {std::max(box.max.x, v.pos.x), std::max(box.max.y, v.pos.y), std::max(box.max.z, v.pos.z)};
                if (wall) front = std::min(front, v.pos.z);
            }
        };
        for (; last < mesh.glyphs.size() && mesh.glyphs[last].text_index == text_index; ++last) {
            add(mesh.glyphs[last].walls, true);
            add(mesh.glyphs[last].caps, false);
        }
        const text3d::LetterPieces* letter = table.find(text_index);
        if (letter && box.min.x <= box.max.x) {
            if (front > box.max.z) front = box.min.z;  // 奥行きが無い
            const Vec2 lo = letter->glyph->lo, size = letter->glyph->hi - letter->glyph->lo;
            const float sx = size.x > 0.0f ? (box.max.x - box.min.x) / size.x : 0.0f, sy = size.y > 0.0f ? (box.max.y - box.min.y) / size.y : 0.0f;
            const std::size_t at = out.size();
            for (std::size_t k = 0; k < letter->groups.size(); ++k) {
                PieceOutline& o = out.emplace_back();
                o.ref = {static_cast<int>(text_index), static_cast<int>(k)};
                o.number = letter->first + static_cast<int>(k);
                o.glyph = first;
                for (std::size_t i = first; i < last; ++i) {
                    if (mesh.glyphs[i].piece == static_cast<int>(k)) o.glyph = i;
                }
            }
            for (std::size_t i = 0; i < letter->glyph->pieces.size(); ++i) {
                PieceOutline& o = out[at + static_cast<std::size_t>(letter->group_of[i])];
                for (const text3d::Contour& c : letter->glyph->pieces[i].contours) {
                    std::vector<Vec3>& line = o.contours.emplace_back();
                    line.reserve(c.size());
                    for (const Vec2 p : c) line.push_back({box.min.x + (p.x - lo.x) * sx, box.min.y + (p.y - lo.y) * sy, front});
                }
            }
        }
        first = last;
    }
    return out;
}

std::vector<ScreenPiece> screen_pieces(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, std::u32string_view text,
                                       std::span<const PieceOutline> outlines, const FrameCamera& camera, float width, float height,
                                       const ShapeLookup& shape_of) {
    std::vector<ScreenPiece> out;
    if (outlines.empty()) return out;
    bool whole = false;
    const std::vector<text3d::GlyphPose> poses = text_poses(mesh, text, object.effects.anim, whole);
    const SceneIds ids(scene);
    const DrawDeform deform = draw_deform(scene, object, mesh, &ids);
    text3d::Mat4 place = world_matrix(scene, object, &ids);
    if (const std::shared_ptr<const CopyList> copies = SceneCopies(scene, shape_of, &ids).get(object, mesh)) {
        if (copies->items.empty()) return out;
        place = place * text3d::to_mat4(copies->items.front());
    }
    const text3d::Mat4 m = camera.view_proj * place;
    for (const PieceOutline& o : outlines) {
        const text3d::GlyphPose* pose = o.glyph < poses.size() ? &poses[o.glyph] : nullptr;
        if (pose && pose->opacity <= text3d::kOpacityEpsilon) continue;
        ScreenPiece s;
        s.ref = o.ref;
        s.number = o.number;
        s.depth = std::numeric_limits<float>::infinity();
        bool behind = false;
        for (const std::vector<Vec3>& line : o.contours) {
            std::vector<Vec2>& to = s.contours.emplace_back();
            to.reserve(line.size());
            for (Vec3 p : line) {
                if (pose && !pose->identity) p = pose->linear * (p - pose->anchor) + pose->anchor + pose->offset;
                if (!deform.empty()) p = deform.point(p);
                const text3d::Vec4 v = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
                if (!(v.w > camera.near_z)) {
                    behind = true;
                    break;
                }
                s.depth = std::min(s.depth, v.w);
                to.push_back({(v.x / v.w * 0.5f + 0.5f) * width, (0.5f - v.y / v.w * 0.5f) * height});
            }
            if (behind) break;
        }
        if (!behind) out.push_back(std::move(s));
    }
    return out;
}

std::optional<PieceRef> pick_piece(std::span<const ScreenPiece> pieces, Vec2 at) {
    const ScreenPiece* hit = nullptr;
    for (const ScreenPiece& s : pieces) {
        if (hit && hit->depth <= s.depth) continue;
        bool in = false;
        for (const std::vector<Vec2>& c : s.contours) {
            for (std::size_t i = 0, k = c.size() - 1; i < c.size(); k = i++) {
                if ((c[i].y > at.y) != (c[k].y > at.y) && at.x < (c[k].x - c[i].x) * (at.y - c[i].y) / (c[k].y - c[i].y) + c[i].x) in = !in;
            }
        }
        if (in) hit = &s;
    }
    return hit ? std::optional(hit->ref) : std::nullopt;
}

}  // namespace scene3d
