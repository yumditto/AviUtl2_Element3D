#include "scene3d/perf_report.hpp"

#include <algorithm>
#include <cstdio>

namespace scene3d {

namespace {

std::string number(const char* fmt, double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), fmt, v);
    return buf;
}

std::string ms_text(double v) { return number(v < 9.995 ? "%.2f" : "%.1f", v); }

// 表の列の区切り・改行になる文字を置き換える
std::string cell(std::string s) {
    for (char& c : s) {
        if (c == '|') c = '/';
        if (c == '\n' || c == '\r') c = ' ';
    }
    return s;
}

}  // namespace

PerfStat perf_stat(std::vector<double> values) {
    std::erase_if(values, [](double v) { return !(v >= 0.0); });
    PerfStat s;
    s.count = static_cast<int>(values.size());
    if (values.empty()) return s;
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2;
    s.median = values.size() % 2 == 1 ? values[mid] : (values[mid - 1] + values[mid]) * 0.5;
    s.max = values.back();
    return s;
}

bool perf_memory_missing(std::span<const PerfSceneResult> scenes) {
    return std::any_of(scenes.begin(), scenes.end(), [](const PerfSceneResult& s) { return s.frames > 0 && s.memory_mb.count == 0; });
}

std::string perf_ms_text(const PerfStat& stat, double value) { return stat.count > 0 ? ms_text(value) : "—"; }
std::string perf_mb_text(const PerfStat& stat, double value) { return stat.count > 0 ? number("%.0f", value) : "—"; }

std::string perf_table(const PerfMachine& machine, std::span<const PerfSceneResult> scenes) {
    std::string out = "- GPU: " + cell(machine.gpu) + " (ドライバ " + cell(machine.driver) + ")\n";
    out += "- 解像度: " + std::to_string(machine.width) + "×" + std::to_string(machine.height) + "\n";
    out += "- プラグイン: " + cell(machine.version) + "\n";
    out += "- 日時: " + cell(machine.date) + "\n\n";
    out += "| 場面 | GPU 中央値 (ms) | GPU 最大 (ms) | 合計 中央値 (ms) | 合計 最大 (ms) | GPUメモリ 中央値 (MB) | GPUメモリ 最大 (MB) | 初回 (ms) | 三角形 | 回数 |\n";
    out += "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::string notes;
    for (const PerfSceneResult& s : scenes) {
        out += "| " + cell(s.label) + " | " + perf_ms_text(s.gpu_ms, s.gpu_ms.median) + " | " + perf_ms_text(s.gpu_ms, s.gpu_ms.max) + " | " +
               perf_ms_text(s.total_ms, s.total_ms.median) + " | " + perf_ms_text(s.total_ms, s.total_ms.max) + " | " +
               perf_mb_text(s.memory_mb, s.memory_mb.median) + " | " + perf_mb_text(s.memory_mb, s.memory_mb.max) + " | " +
               (s.first_ms >= 0.0 ? number("%.0f", s.first_ms) : std::string("—")) + " | " + std::to_string(s.triangles) + " | " +
               std::to_string(s.frames) + " |\n";
        if (!s.note.empty()) notes += "- " + cell(s.label) + ": " + cell(s.note) + "\n";
    }
    if (perf_memory_missing(scenes)) notes += "- GPUメモリ: この環境では量を取れません\n";
    if (!notes.empty()) out += "\n" + notes;
    return out;
}

}  // namespace scene3d
