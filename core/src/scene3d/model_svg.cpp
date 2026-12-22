// SVG を読み、色ごとの平らな形を押し出す (S4-7、NanoSVG + Clipper2)。
// - 図形 (path・rect・circle・polygon など。変形込み) の塗りと線を、それぞれ 1 つの形として描く順に並べる。
// - 色 (塗り・線の色) ごとに質感を 1 つ作る。グラデーションは止まる点の色の平均にする。
// - 押し出すときは、後から描く形が上に来るよう、重なった所を前の形から切り取る (同じ奥行きの面がちらつかないように)。
//   そのあと同じ色の形を 1 つにまとめ、文字と同じ部品 (tessellate・extrude・ベベル) で押し出す。
// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出すので、include の範囲だけ止める (bevel.cpp と同じ)
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#include <nanosvg.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include "model_internal.hpp"
#include "scene3d/shape.hpp"
#include "text3d/bevel.hpp"
#include "text3d/extrude.hpp"
#include "text3d/tessellate.hpp"

namespace scene3d {

namespace {

constexpr int kClipperPrecision = 2;  // 0.01px

void add_note(ModelFile& file, std::string note) {
    if (std::find(file.notes.begin(), file.notes.end(), note) == file.notes.end()) file.notes.push_back(std::move(note));
}

// NanoSVG の色 (0xAABBGGRR) → sRGB 0〜1
Vec3 svg_rgb(unsigned int c) {
    return {static_cast<float>(c & 0xffu) / 255.0f, static_cast<float>((c >> 8) & 0xffu) / 255.0f,
            static_cast<float>((c >> 16) & 0xffu) / 255.0f};
}

// 塗りの色 (sRGB)。グラデーションは止まる点の平均。塗らないなら false
bool paint_color(const NSVGpaint& p, Vec3& out, bool& gradient) {
    if (p.type == NSVG_PAINT_COLOR) {
        out = svg_rgb(p.color);
        return true;
    }
    if ((p.type == NSVG_PAINT_LINEAR_GRADIENT || p.type == NSVG_PAINT_RADIAL_GRADIENT) && p.gradient &&
        p.gradient->nstops > 0) {
        Vec3 sum{};
        for (int i = 0; i < p.gradient->nstops; ++i) sum = sum + svg_rgb(p.gradient->stops[i].color);
        out = sum * (1.0f / static_cast<float>(p.gradient->nstops));
        gradient = true;
        return true;
    }
    return false;
}

std::string hex_name(Vec3 c) {
    const auto b = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", b(c.x), b(c.y), b(c.z));
    return buf;
}

}  // namespace

ModelFile parse_svg(std::string_view text) {
    ModelFile file;
    file.format = ModelFormat::Svg;
    std::string buf(text);  // NanoSVG は書き換えながら読む
    NSVGimage* image = nsvgParse(buf.data(), "px", 96.0f);
    if (!image) {
        file.error = "SVG を読めません";
        return file;
    }
    std::map<std::string, std::uint32_t> colors;  // 色の名前 → 質感の番号
    const auto material_of = [&](Vec3 srgb) {
        const std::string name = hex_name(srgb);
        const auto it = colors.find(name);
        if (it != colors.end()) return it->second;
        const auto i = static_cast<std::uint32_t>(file.materials.size());
        colors[name] = i;
        ModelMaterial m;
        m.name = name;
        m.base_color = text3d::srgb_to_linear(srgb);
        m.metallic = 0.0f;
        m.roughness = 0.4f;
        file.materials.push_back(std::move(m));
        return i;
    };
    bool any_bounds = false;
    bool gradient = false, dashed = false;
    for (const NSVGshape* s = image->shapes; s; s = s->next) {
        if (!(s->flags & NSVG_FLAGS_VISIBLE) || !(s->opacity > 0.0f)) continue;
        std::vector<SvgPath> paths;
        for (const NSVGpath* p = s->paths; p; p = p->next) {
            if (p->npts < 2) continue;
            SvgPath sp;
            sp.closed = p->closed != 0;
            sp.points.reserve(static_cast<std::size_t>(p->npts));
            for (int i = 0; i < p->npts; ++i) sp.points.push_back({p->pts[i * 2], p->pts[i * 2 + 1]});
            paths.push_back(std::move(sp));
        }
        if (paths.empty()) continue;
        SvgShape fill, stroke;
        Vec3 c{};
        // 塗る面積のある輪郭があるか (line・2 点の輪郭は塗らない。NanoSVG は line にも既定の塗り (黒) を付ける)
        bool has_area = false;
        for (const SvgPath& sp : paths) {
            double a = 0.0;
            for (std::size_t i = 0; i < sp.points.size(); ++i) {
                const text3d::Vec2 p0 = sp.points[i], p1 = sp.points[(i + 1) % sp.points.size()];
                a += static_cast<double>(p0.x) * p1.y - static_cast<double>(p1.x) * p0.y;
            }
            has_area = has_area || std::abs(a) > 1e-6;
        }
        const bool has_fill = has_area && paint_color(s->fill, c, gradient);
        if (has_fill) {
            fill.material = material_of(c);
            fill.paths = paths;
            fill.fill_rule = s->fillRule == NSVG_FILLRULE_EVENODD ? text3d::FillRule::EvenOdd : text3d::FillRule::NonZero;
        }
        const bool has_stroke = s->strokeWidth > 0.0f && paint_color(s->stroke, c, gradient);
        if (has_stroke) {
            stroke.material = material_of(c);
            stroke.paths = std::move(paths);
            stroke.stroke_width = s->strokeWidth;
            stroke.join = s->strokeLineJoin == NSVG_JOIN_ROUND   ? SvgLineJoin::Round
                          : s->strokeLineJoin == NSVG_JOIN_BEVEL ? SvgLineJoin::Bevel
                                                                 : SvgLineJoin::Miter;
            stroke.cap = s->strokeLineCap == NSVG_CAP_ROUND    ? SvgLineCap::Round
                         : s->strokeLineCap == NSVG_CAP_SQUARE ? SvgLineCap::Square
                                                               : SvgLineCap::Butt;
            stroke.miter_limit = s->miterLimit > 0.0f ? s->miterLimit : 4.0f;
            dashed = dashed || s->strokeDashCount > 0;
        }
        if (!has_fill && !has_stroke) continue;
        // 描く順 (paint-order): 線が先なら線 → 塗り
        const bool stroke_first = (s->paintOrder & 3) == NSVG_PAINT_STROKE;
        if (stroke_first && has_stroke) file.svg.push_back(stroke);
        if (has_fill) file.svg.push_back(std::move(fill));
        if (!stroke_first && has_stroke) file.svg.push_back(std::move(stroke));
        // 範囲 (線の太さの半分を足す)
        const float pad = has_stroke ? s->strokeWidth * 0.5f : 0.0f;
        const Vec3 lo{s->bounds[0] - pad, s->bounds[1] - pad, 0.0f};
        const Vec3 hi{s->bounds[2] + pad, s->bounds[3] + pad, 0.0f};
        if (!any_bounds) {
            file.bounds = {lo, hi};
            any_bounds = true;
        }
        file.bounds.min = {std::min(file.bounds.min.x, lo.x), std::min(file.bounds.min.y, lo.y), 0.0f};
        file.bounds.max = {std::max(file.bounds.max.x, hi.x), std::max(file.bounds.max.y, hi.y), 0.0f};
    }
    nsvgDelete(image);
    if (text.find("<text") != std::string_view::npos) add_note(file, "SVG の文字 (text) は読みません。アウトライン化してから保存してください");
    if (gradient) add_note(file, "グラデーションは平均の色 1 つで読みます");
    if (dashed) add_note(file, "破線は実線で読みます");
    if (file.svg.empty()) file.error = "塗りか線のある図形がありません";
    if (file.materials.empty()) file.materials.push_back({});
    return file;
}

namespace detail {

namespace {

// 3 次ベジェの並びを折れ線にする (座標は scale・offset をかけた後)
std::vector<text3d::Vec2> flatten(const SvgPath& path, float scale, text3d::Vec2 offset, float tolerance) {
    std::vector<text3d::Vec2> out;
    if (path.points.empty()) return out;
    const auto at = [&](std::size_t i) { return path.points[i] * scale + offset; };
    out.push_back(at(0));
    for (std::size_t i = 0; i + 3 < path.points.size(); i += 3) {
        const text3d::Vec2 p0 = at(i), c1 = at(i + 1), c2 = at(i + 2), p1 = at(i + 3);
        const int n = text3d::cubic_segments(p0, c1, c2, p1, tolerance);
        for (int k = 1; k <= n; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(n);
            const float u = 1.0f - t;
            out.push_back(p0 * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + p1 * (t * t * t));
        }
    }
    // 続けて同じ点は除く
    std::vector<text3d::Vec2> clean;
    clean.reserve(out.size());
    for (const text3d::Vec2& p : out) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        if (!clean.empty() && std::abs(clean.back().x - p.x) < 1e-4f && std::abs(clean.back().y - p.y) < 1e-4f) continue;
        clean.push_back(p);
    }
    return clean;
}

Clipper2Lib::PathD to_path(const std::vector<text3d::Vec2>& pts) {
    Clipper2Lib::PathD p;
    p.reserve(pts.size());
    for (const text3d::Vec2& v : pts) p.emplace_back(v.x, v.y);
    return p;
}

// 1 つの形の塗る所
Clipper2Lib::PathsD shape_region(const SvgShape& s, float scale, text3d::Vec2 offset, float tolerance) {
    using namespace Clipper2Lib;
    if (s.stroke_width <= 0.0f) {
        PathsD paths;
        for (const SvgPath& sp : s.paths) {
            std::vector<text3d::Vec2> pts = flatten(sp, scale, offset, tolerance);
            if (pts.size() >= 3) paths.push_back(to_path(pts));  // 開いた輪郭も閉じて塗る (SVG と同じ)
        }
        if (paths.empty()) return {};
        return Union(paths, s.fill_rule == text3d::FillRule::EvenOdd ? FillRule::EvenOdd : FillRule::NonZero,
                     kClipperPrecision);
    }
    const double half = static_cast<double>(s.stroke_width) * static_cast<double>(scale) * 0.5;
    if (!(half > 0.0)) return {};
    const JoinType jt = s.join == SvgLineJoin::Round   ? JoinType::Round
                        : s.join == SvgLineJoin::Bevel ? JoinType::Bevel
                                                       : JoinType::Miter;
    const EndType open_end = s.cap == SvgLineCap::Round    ? EndType::Round
                             : s.cap == SvgLineCap::Square ? EndType::Square
                                                           : EndType::Butt;
    PathsD closed, open;
    for (const SvgPath& sp : s.paths) {
        std::vector<text3d::Vec2> pts = flatten(sp, scale, offset, tolerance);
        if (pts.size() < 2) continue;
        if (sp.closed && pts.size() >= 3) {
            closed.push_back(to_path(pts));
        } else {
            open.push_back(to_path(pts));
        }
    }
    // 丸い角・端の折れ線の細かさ (曲線と同じ)
    const double arc = static_cast<double>(std::max(tolerance, 0.01f));
    const double miter = std::max(static_cast<double>(s.miter_limit), 1.0);
    PathsD out;
    if (!closed.empty()) {
        PathsD r = InflatePaths(closed, half, jt, EndType::Joined, miter, kClipperPrecision, arc);
        out.insert(out.end(), r.begin(), r.end());
    }
    if (!open.empty()) {
        PathsD r = InflatePaths(open, half, jt, open_end, miter, kClipperPrecision, arc);
        out.insert(out.end(), r.begin(), r.end());
    }
    if (out.empty()) return {};
    return Union(out, FillRule::NonZero, kClipperPrecision);
}

}  // namespace

void build_svg_mesh(const ModelFile& file, const Object& object, bool draft, float scale, text3d::Vec2 offset,
                    text3d::TextMesh& mesh) {
    using namespace Clipper2Lib;
    const auto finite_or = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
    const auto clamp_quality = [](text3d::BevelQuality q) {
        const int v = std::clamp(static_cast<int>(q), 0, static_cast<int>(text3d::BevelQuality::Count) - 1);
        return static_cast<text3d::BevelQuality>(v);
    };
    const text3d::BevelQuality quality = draft ? text3d::BevelQuality::Standard : clamp_quality(object.bevel.quality);
    const float tolerance = draft ? kDraftCurveTolerance : text3d::bevel_quality_curve_tolerance(quality);

    // 形ごとの塗る所 → 後の形と重なる所を切り取る
    const std::size_t n = file.svg.size();
    std::vector<PathsD> regions(n);
    for (std::size_t i = 0; i < n; ++i) regions[i] = shape_region(file.svg[i], scale, offset, tolerance);
    PathsD cover;
    for (std::size_t k = n; k-- > 0;) {
        if (regions[k].empty()) continue;
        PathsD own = regions[k];
        if (!cover.empty()) regions[k] = Difference(own, cover, FillRule::NonZero, kClipperPrecision);
        cover = cover.empty() ? own : Union(cover, own, FillRule::NonZero, kClipperPrecision);
    }
    // 色 (質感) ごとにまとめる
    std::map<std::uint32_t, PathsD> by_slot;
    for (std::size_t i = 0; i < n; ++i) {
        if (regions[i].empty()) continue;
        PathsD& dst = by_slot[file.svg[i].material];
        dst.insert(dst.end(), regions[i].begin(), regions[i].end());
    }

    text3d::ExtrudeParams ep;
    ep.depth = std::max(finite_or(object.model.depth, 0.0f), 0.0f);
    const float bw = std::max(finite_or(object.bevel.width, 0.0f), 0.0f);
    const float bd = std::max(finite_or(object.bevel.depth, 0.0f), 0.0f);
    if (bw > 0.0f && bd > 0.0f && object.bevel.sides != text3d::BevelSides::None) {
        text3d::BevelParams& b = ep.bevel;
        b.sides = object.bevel.sides == text3d::BevelSides::Both ? text3d::BevelSides::Both : text3d::BevelSides::Front;
        b.profile = object.bevel.profile;
        b.width = bw;
        b.depth = bd;
        int segments = object.bevel.segments > 0 ? object.bevel.segments
                                                 : text3d::auto_bevel_segments(b.profile, bw, bd, quality, 4);
        if (draft) segments = std::min(segments, kDraftMaxBevelSegments);
        b.segments = std::clamp(segments, 1, text3d::kMaxBevelSegments);
        b.notch = object.bevel.notch == text3d::BevelNotch::Sharp ? text3d::BevelNotch::Sharp : text3d::BevelNotch::Round;
    }
    for (auto& [slot, paths] : by_slot) {
        const PathsD merged = Union(paths, FillRule::NonZero, kClipperPrecision);
        text3d::Outline outline;
        outline.fill_rule = text3d::FillRule::NonZero;
        for (const PathD& p : merged) {
            if (p.size() < 3) continue;
            text3d::Contour c;
            c.reserve(p.size());
            for (const PointD& q : p) c.push_back({static_cast<float>(q.x), static_cast<float>(q.y)});
            outline.contours.push_back(std::move(c));
        }
        const text3d::FlatShape shape = text3d::tessellate(outline);
        if (shape.empty()) continue;
        text3d::ExtrudedGlyph g = text3d::extrude(shape, ep);
        g.material = slot;  // 質感の番号 (上限なし)。頂点の面は 36 個目まで
        if (!g.empty()) mesh.glyphs.push_back(std::move(g));
    }
    // UV は絵の全体を 0〜1 に (色ごとの塊に分かれていても 1 枚の画像がかかる)。面の種類を質感の番号に変える前に決める
    bool any = false;
    text3d::Bounds box{};
    for (const text3d::ExtrudedGlyph& g : mesh.glyphs) {
        for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
            if (list->empty()) continue;
            const text3d::Bounds b = text3d::compute_bounds(*list);
            if (!any) box = b;
            any = true;
            box.min = {std::min(box.min.x, b.min.x), std::min(box.min.y, b.min.y), std::min(box.min.z, b.min.z)};
            box.max = {std::max(box.max.x, b.max.x), std::max(box.max.y, b.max.y), std::max(box.max.z, b.max.z)};
        }
    }
    for (text3d::ExtrudedGlyph& g : mesh.glyphs) {
        const text3d::FaceId face =
            model_material_face(static_cast<int>(std::min<std::uint32_t>(g.material, kMaxModelMaterials - 1)));
        for (text3d::TriangleList* list : {&g.walls, &g.caps}) {
            text3d::finish_extrude_uvs(*list, box);
            for (text3d::MeshVertex& v : *list) v.face = face;
        }
    }
}

}  // namespace detail

}  // namespace scene3d
