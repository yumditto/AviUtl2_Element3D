#include "scene3d/light_profile.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <functional>
#include <list>
#include <mutex>
#include <optional>

#include "model_internal.hpp"
#include "scene3d/model.hpp"

namespace scene3d {

namespace {

constexpr double kPi = 3.14159265358979;
constexpr double kDeg = 180.0 / kPi;
constexpr std::uint64_t kMaxFileSize = 32u << 20;  // ふつうは数 KB
constexpr int kMaxAngles = 4096;

// 空白・カンマで区切った数を順に読む
class Numbers {
public:
    explicit Numbers(std::string_view text) : text_(text) {}
    std::optional<double> next() {
        const auto gap = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == '\x1a' || c == '\0'; };
        while (pos_ < text_.size() && gap(text_[pos_])) ++pos_;
        if (pos_ < text_.size() && text_[pos_] == '+') ++pos_;  // from_chars は + を読まない
        const std::size_t first = pos_;
        while (pos_ < text_.size() && !gap(text_[pos_])) ++pos_;
        if (first == pos_) return std::nullopt;
        double v = 0.0;
        const auto r = std::from_chars(text_.data() + first, text_.data() + pos_, v);
        if (r.ec != std::errc{} || r.ptr != text_.data() + pos_ || !std::isfinite(v)) return std::nullopt;
        return v;
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
};

// 読んだままの表
struct Measured {
    int type = 1;                // 1 = C、2 = B、3 = A
    std::vector<double> v, h;    // 縦・横の角度 (度。小さい順)
    std::vector<double> candela; // [横][縦]

    double raw(std::size_t hi, std::size_t vi) const { return candela[hi * v.size() + vi]; }
    double column(std::size_t hi, double angle) const {
        constexpr double kSlack = 0.01;
        if (angle < v.front() - kSlack || angle > v.back() + kSlack) return 0.0;  // 測っていない向きは光らない
        const auto it = std::upper_bound(v.begin(), v.end(), angle);
        if (it == v.begin()) return raw(hi, 0);
        if (it == v.end()) return raw(hi, v.size() - 1);
        const auto b = static_cast<std::size_t>(it - v.begin()), a = b - 1;
        const double t = (angle - v[a]) / (v[b] - v[a]);
        return raw(hi, a) * (1.0 - t) + raw(hi, b) * t;
    }
    double between(std::size_t a, std::size_t b, double t, double angle) const { return column(a, angle) * (1.0 - t) + column(b, angle) * t; }
    double lerp_h(double vertical, double horizontal) const {
        const auto it = std::upper_bound(h.begin(), h.end(), horizontal);
        if (it == h.begin()) return column(0, vertical);
        if (it == h.end()) return column(h.size() - 1, vertical);
        const auto b = static_cast<std::size_t>(it - h.begin()), a = b - 1;
        return between(a, b, (horizontal - h[a]) / (h[b] - h[a]), vertical);
    }
    // タイプ C: vertical = 真下からの角度、horizontal = 0〜360
    double type_c(double vertical, double horizontal) const {
        const double first = h.front(), last = h.back();
        const auto near = [](double a, double b) { return std::abs(a - b) < 0.5; };
        if (h.size() == 1) return column(0, vertical);  // 軸のまわりに同じ
        if (near(first, 0.0) && near(last, 90.0)) {      // 4 つに同じ
            horizontal = std::fmod(horizontal, 180.0);
            if (horizontal > 90.0) horizontal = 180.0 - horizontal;
        } else if (near(first, 0.0) && near(last, 180.0)) {  // 0-180 度の面で折り返し
            if (horizontal > 180.0) horizontal = 360.0 - horizontal;
        } else if (near(first, 90.0) && near(last, 270.0)) {  // 90-270 度の面で折り返し
            if (horizontal < 90.0) horizontal = 180.0 - horizontal;
            if (horizontal > 270.0) horizontal = 540.0 - horizontal;
        } else {  // ひと回り。最後の角度から最初の角度へつなぐ
            if (horizontal < first) horizontal += 360.0;
            if (horizontal > last) return between(h.size() - 1, 0, (horizontal - last) / std::max(first + 360.0 - last, 1e-6), vertical);
        }
        return lerp_h(vertical, horizontal);
    }
    // タイプ A・B: 正面が (0, 0)。横が 0 度から始まれば左右対称、縦も同じ
    double type_ab(double vertical, double horizontal) const {
        if (h.front() > -0.5) horizontal = std::abs(horizontal);
        if (v.front() > -0.5) vertical = std::abs(vertical);
        if (h.size() > 1 && (horizontal < h.front() - 0.01 || horizontal > h.back() + 0.01)) return 0.0;
        return lerp_h(vertical, horizontal);
    }
    // ライトの右・上・照らす向きの成分 (長さ 1)
    double toward(double right, double up, double forward) const {
        if (type == 1) {
            double phi = std::atan2(up, right) * kDeg;
            if (phi < 0.0) phi += 360.0;
            return type_c(std::acos(std::clamp(forward, -1.0, 1.0)) * kDeg, phi);
        }
        if (type == 3) return type_ab(std::asin(std::clamp(up, -1.0, 1.0)) * kDeg, std::atan2(right, forward) * kDeg);
        return type_ab(std::atan2(up, forward) * kDeg, std::asin(std::clamp(right, -1.0, 1.0)) * kDeg);
    }
};

LightProfile failed(std::string why) {
    LightProfile p;
    p.error = std::move(why);
    return p;
}

// LM-63-2019 の見出し (1 行目が IES:LM-63-2019)
bool is_2019(std::string_view text) { return text.substr(0, std::min(text.find('\n'), text.size())).find("LM-63-2019") != std::string_view::npos; }

}  // namespace

float LightProfile::at(float theta, float phi) const {
    if (table.empty()) return 1.0f;
    const float y = std::clamp(theta / static_cast<float>(kPi) * static_cast<float>(kRows) - 0.5f, 0.0f, static_cast<float>(kRows - 1));
    const float x = phi / static_cast<float>(2.0 * kPi) * static_cast<float>(kColumns) - 0.5f;
    const float xf = std::floor(x);
    const auto wrap = [](int c) { return static_cast<std::size_t>(((c % kColumns) + kColumns) % kColumns); };
    const std::size_t x0 = wrap(static_cast<int>(xf)), x1 = wrap(static_cast<int>(xf) + 1);
    const std::size_t y0 = static_cast<std::size_t>(y), y1 = std::min<std::size_t>(y0 + 1, kRows - 1);
    const float tx = x - xf, ty = y - static_cast<float>(y0);
    const auto read = [&](std::size_t r, std::size_t c) { return table[r * kColumns + c]; };
    const float a = read(y0, x0) + (read(y0, x1) - read(y0, x0)) * tx;
    const float b = read(y1, x0) + (read(y1, x1) - read(y1, x0)) * tx;
    return a + (b - a) * ty;
}

float LightProfile::sample(float right, float up, float forward) const {
    return at(std::acos(std::clamp(forward, -1.0f, 1.0f)), right == 0.0f && up == 0.0f ? 0.0f : std::atan2(up, right));
}

LightProfile parse_ies(std::string_view text) {
    // 見出し ([MANUFAC] など) は TILT= の行まで。使わない
    std::size_t line = 0;
    std::string_view tilt;
    bool found = false;
    while (line < text.size() && !found) {
        const std::size_t end = std::min(text.find('\n', line), text.size());
        std::string_view row = text.substr(line, end - line);
        while (!row.empty() && (row.front() == ' ' || row.front() == '\t')) row.remove_prefix(1);
        if (row.starts_with("TILT")) {
            const std::size_t eq = row.find('=');
            tilt = eq == std::string_view::npos ? std::string_view{} : row.substr(eq + 1);
            while (!tilt.empty() && (tilt.front() == ' ' || tilt.front() == '\t')) tilt.remove_prefix(1);
            found = true;
        }
        line = end + 1;
    }
    if (!found) return failed("IES ファイルではありません (TILT の行がありません)");

    Numbers in(text.substr(std::min(line, text.size())));
    bool broken = false;
    const auto number = [&] {
        const std::optional<double> v = in.next();
        if (!v) broken = true;
        return v.value_or(0.0);
    };
    const auto count = [&] {
        const double v = number();
        if (v < 1.0 || v > kMaxAngles) broken = true;
        return broken ? 0 : static_cast<std::size_t>(v);
    };
    if (tilt.starts_with("INCLUDE")) {
        number();  // ランプの向き
        const std::size_t pairs = count();
        for (std::size_t i = 0; i < 2 * pairs && !broken; ++i) number();
    }
    number();  // ランプの数
    number();  // ランプ 1 つの光束 (-1 なら光度が絶対値)
    double scale = number();
    const std::size_t nv = count(), nh = count();
    const double type = number();
    for (int i = 0; i < 4; ++i) number();  // 単位・光る面の幅・長さ・高さ
    // 安定器の係数と、ランプの係数 (1986・1991 年の版。1995・2002 年は 1)。0 と書くファイルがあるので 0 以下は使わない。
    // 2019 年の版の 2 つめは係数ではなく、ファイルの作り方の番号 (1.00001・1.1 など)
    const double ballast = number(), lamp = number();
    if (ballast > 0.0) scale *= ballast;
    if (lamp > 0.0 && !is_2019(text)) scale *= lamp;
    number();  // 消費電力
    if (broken) return failed("IES ファイルの数が読めません");
    if (type != 1.0 && type != 2.0 && type != 3.0) return failed("IES ファイルの測り方の種類が正しくありません");

    // 数 1 つに 1 文字は要る。大きすぎる個数で表の場所を取らない
    if (nv * nh > text.size()) return failed("IES ファイルが途中で終わっているか、数でない文字があります");

    Measured m;
    m.type = static_cast<int>(type);
    const auto fill = [&](std::vector<double>& to, std::size_t n) {
        to.reserve(n);
        for (std::size_t i = 0; i < n && !broken; ++i) to.push_back(number());
    };
    fill(m.v, nv);
    fill(m.h, nh);
    fill(m.candela, nv * nh);
    if (broken) return failed("IES ファイルが途中で終わっているか、数でない文字があります");
    const auto rising = [](const std::vector<double>& a) { return std::adjacent_find(a.begin(), a.end(), std::greater_equal<>()) == a.end(); };
    if (!rising(m.v) || !rising(m.h)) return failed("IES ファイルの角度が小さい順に並んでいません");
    double peak = 0.0;
    for (double& c : m.candela) {
        c = std::max(c * scale, 0.0);
        peak = std::max(peak, c);
    }
    if (!(peak > 0.0) || !std::isfinite(peak)) return failed("IES ファイルの光の強さが 0 です");

    static std::atomic<std::uint64_t> next_id{1};
    LightProfile p;
    p.id = next_id.fetch_add(1);
    p.max_candela = static_cast<float>(peak);
    p.table.resize(static_cast<std::size_t>(LightProfile::kRows * LightProfile::kColumns));
    double flux = 0.0;
    for (int r = 0; r < LightProfile::kRows; ++r) {
        const double lo = r * kPi / LightProfile::kRows, hi = (r + 1) * kPi / LightProfile::kRows, theta = 0.5 * (lo + hi);
        double ring = 0.0;
        for (int c = 0; c < LightProfile::kColumns; ++c) {
            const double phi = (c + 0.5) * 2.0 * kPi / LightProfile::kColumns;
            const double value = m.toward(std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta));
            ring += value;
            p.table[static_cast<std::size_t>(r * LightProfile::kColumns + c)] = static_cast<float>(value / peak);
        }
        flux += ring * (2.0 * kPi / LightProfile::kColumns) * (std::cos(lo) - std::cos(hi));
    }
    p.lumens = static_cast<float>(flux);
    // 開き: 両側で、一番明るい角度から外へ見て、明るさが半分以上の続く所まで (反対側の光 = 上下に光る器具の上向きは入れない)
    for (const double side : {1.0, -1.0}) {
        const auto value = [&](double a) { return m.toward(side * std::sin(a / kDeg), 0.0, std::cos(a / kDeg)); };
        double widest = 0.0, top = 0.0;
        for (double a = 0.0; a <= 180.0; a += 0.25) {
            const double c = value(a);
            if (c > top * (1.0 + 1e-9)) {
                top = c;
                widest = a;
            }
        }
        if (top < 0.5 * peak) continue;
        while (widest < 180.0 && value(widest + 0.25) >= 0.5 * peak) widest += 0.25;
        p.beam_angle += static_cast<float>(widest);
    }
    return p;
}

std::shared_ptr<const LightProfile> load_light_profile(const AssetPath& file, std::string_view project_file) {
    if (file.empty()) return nullptr;
    static const auto missing = std::make_shared<const LightProfile>(failed("ファイルが見つかりません"));
    const std::optional<FileStamp> stamp = find_asset(file, project_file);
    if (!stamp) return missing;
    static std::mutex mutex;
    static std::list<std::pair<FileStamp, std::shared_ptr<const LightProfile>>> recent;  // 前ほど新しい
    const std::lock_guard lock(mutex);
    for (auto it = recent.begin(); it != recent.end(); ++it) {
        if (it->first != *stamp) continue;
        recent.splice(recent.begin(), recent, it);
        return recent.front().second;
    }
    LightProfile p;
    if (stamp->size > kMaxFileSize) {
        p = failed("ファイルが大きすぎます");
    } else if (const std::optional<std::string> text = detail::read_file(stamp->path); !text) {
        p = failed("ファイルを開けません");
    } else {
        p = parse_ies(*text);
    }
    std::erase_if(recent, [&](const auto& e) { return e.first.path == stamp->path; });  // 古い版は捨てる
    recent.emplace_front(*stamp, std::make_shared<const LightProfile>(std::move(p)));
    if (recent.size() > 32) recent.pop_back();
    return recent.front().second;
}

}  // namespace scene3d
