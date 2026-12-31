#include "perf_panel.hpp"

#include <memory>
#include <string>
#include <vector>

#include "common.hpp"
#include "perf_run.hpp"
#include "ui_widgets.hpp"

namespace scene3d::plugin {

namespace {

PerfJob g_job;
std::shared_ptr<const PerfResult> g_logged;  // ログに出した結果

void draw_running() {
    const PerfProgress p = g_job.progress();
    ui::prop_row("進み具合");
    ui::value_text(to_utf8(format(L"%d%%  %ls (%d/%d)", p.percent, from_utf8(perf_scene_label(static_cast<PerfScene>(p.scene))).c_str(),
                                  p.scene + 1, kPerfSceneCount)).c_str());
    ui::begin_disabled(g_job.cancelling());
    if (ui::button("中止##perf", "今の 1 枚を描き終えたら止めます")) g_job.cancel();
    ui::end_disabled();
    ui::note("終わるまで操作しないでください。ほかの描画が重なると、値が大きく出ます");
}

void draw_result(const PerfResult& r) {
    if (!r.error.empty()) {
        ui::error(to_utf8(r.error).c_str());
        return;
    }
    if (r.cancelled) {
        ui::note("中止しました");
        return;
    }
    static const std::vector<std::string> kHeaders = {"場面", "GPU ms", "合計 ms", "メモリ MB"};
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> details;
    for (const PerfSceneResult& s : r.scenes) {
        rows.push_back({s.label, perf_ms_text(s.gpu_ms, s.gpu_ms.median), perf_ms_text(s.total_ms, s.total_ms.median),
                        perf_mb_text(s.memory_mb, s.memory_mb.median)});
        details.push_back("最大: GPU " + perf_ms_text(s.gpu_ms, s.gpu_ms.max) + " ms・合計 " + perf_ms_text(s.total_ms, s.total_ms.max) +
                          " ms・GPUメモリ " + perf_mb_text(s.memory_mb, s.memory_mb.max) + " MB\n三角形 " + std::to_string(s.triangles) + "・" +
                          std::to_string(s.frames) + " 回の計測");
    }
    ui::value_table("##perf", kHeaders, rows, details);
    ui::note(("1 フレームの中央値。" + r.machine.gpu + " (ドライバ " + r.machine.driver + ")").c_str());
    if (perf_memory_missing(r.scenes)) ui::note("GPUメモリは、この環境では量を取れません");
    for (const PerfSceneResult& s : r.scenes) {
        if (!s.note.empty()) ui::warn((s.label + ": " + s.note).c_str());
    }
}

}  // namespace

void poll_perf() {
    const std::shared_ptr<const PerfResult> result = g_job.running() ? nullptr : g_job.result();
    if (!result || result == g_logged) return;
    g_logged = result;
    if (result->error.empty() && !result->cancelled) log_info(L"[scene3d] 計測の結果\n" + from_utf8(perf_table(result->machine, result->scenes)));
    if (!result->error.empty()) log_warn(L"[scene3d] " + result->error);
}

bool draw_perf_panel(const std::function<void()>& redraw) {
    const std::shared_ptr<const PerfResult> result = g_job.running() ? nullptr : g_job.result();
    const bool done = result && result->error.empty() && !result->cancelled;
    if (g_job.running()) {
        draw_running();
        return false;
    }
    bool started = false;
    if (ui::button("開始##perf", "決まった 5 つの場面を 1920×1080 で描いて、重さを測ります (10〜60 秒)。\n"
                           "今のシーンの内容と品質は関係なく、変わりません。版や PC どうしの比較に使います")) {
        g_job.start(PerfOptions{}, redraw);
        started = true;
    }
    ui::same_line_button("コピー");
    ui::begin_disabled(!done);
    if (ui::button("コピー##perf", done ? "GPU の名前・版・最大の値も入った表を、文字でコピーします" : "計測が終わるとコピーできます") && done) {
        ImGui::SetClipboardText(perf_table(result->machine, result->scenes).c_str());
    }
    ui::end_disabled();
    if (result) draw_result(*result);
    return started;
}

bool perf_busy() { return g_job.running(); }

void cancel_perf() { g_job.cancel(); }

void shutdown_perf() {
    g_job.stop();
    g_logged.reset();
}

}  // namespace scene3d::plugin
