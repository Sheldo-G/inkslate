#ifndef RLCD_UI_APPS_PICS_PAGE_H
#define RLCD_UI_APPS_PICS_PAGE_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <lvgl.h>

#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/apps/pics_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 图片浏览页（工单 17，槽位 id "pics"，注册即点亮主菜单槽位）。
// 单页面双视图（决策记录见工单 17 Comments）：列表视图 ↔ 查看视图，
// 避免独立 picview 页污染主菜单追加段，回退语义自包含。
//
// ┌─ 列表视图（400×300）────────────────┐  ┌─ 查看视图 ────────────────────┐
// │ 图片浏览 · N 张                       │  │ ╔══════════════════════════╗  │
// │  ▶ photo.jpg        ← 选中行反白      │  │ ║  canvas 400×244          ║  │
// │    lines.jpg        （待删时闪烁）     │  │ ║  1-bit 抖动位图           ║  │
// │    ...（7 行滚动窗口）                 │  │ ╚══════════════════════════╝  │
// │ 状态行（无卡/空目录/待删提示）          │  │ <2/5> photo.jpg  适配·Floyd   │
// │ BOOT短=下一项 KEY短=上一项 KEY双击=查看│  │ BOOT短=下一张 KEY短=上一张 …  │
// │ KEY长按=删除 BOOT长按=回主菜单 双击=对话│  │ KEY双击=抖动模式 BOOT长=回列表 │
// └──────────────────────────────────────┘  └──────────────────────────────┘
//
// 键位终稿（工单 17 决策，与 spec 按键表 + 删除节奏统一约定对齐）：
// - 列表视图：BOOT 短按=下一项 / KEY 短按=上一项（环绕，7 行滚动窗口）；
//   KEY 长按=删除节奏（spec 用户故事 36：待删闪烁→再长按真删→BOOT 短按取消
//   →4s 自动取消，DeleteRhythm 组件）；KEY 双击=打开查看视图（KEY 双击全局
//   预留不绑定 → 页面自有语义；KEY 长按已被删除节奏占用，与 listdemo 一致）；
//   BOOT 长按/双击不消费 → 全局兜底（回主菜单 / AI 对话）。
// - 查看视图：BOOT 短按=下一张 / KEY 短按=上一张（环绕）；KEY 长按=cover/
//   contain 切换（工单验收项）；KEY 双击=抖动模式循环（自动→Floyd→Bayer）；
//   BOOT 长按=回列表（本页消费，覆盖全局兜底——与列表 BOOT 长按=回主菜单
//   分层：查看→列表→主菜单逐级回退）；BOOT 双击不消费 → 全局 AI 对话。
//
// 渲染管线（缩放/分类/抖动 = apps/pics_model 纯函数，宿主可测）：
// PicsProvider::Decode（平台解码，设备 esp_new_jpeg 按预算降采样防 PSRAM
// OOM）→ RGB888 缓存（换图/Destroy 才释放，cover/contain 与抖动切换零重解码）
// → PicComputeGeometry → PicToGrayScaled → PicClassify（自动抖动判别）→
// Floyd/Bayer → canvas RGB565 纯黑白像素 → 阈值管线 → 1-bit 屏。
// 解码同步阻塞 UI 线程（数百 ms 级）：解码前先呈现"正在载入"并 lv_refr_now
// 强刷一帧（反射屏慢刷需视觉反馈；按键经投递队列排队不丢）。
class PicsPage : public Page {
public:
    static constexpr const char* kPageId = "pics";
    static constexpr int kCanvasW = 400;   // 查看图画布（底部 3 行文案共 56px）
    static constexpr int kCanvasH = 244;
    static constexpr int kListRows = 7;    // 列表滚动窗口行数（与设置页同节奏）
    // 工单 46：查看画布下移让位反色状态栏（y0..23），画布尺寸/几何不变（渲染逻辑零改动）
    static constexpr int kCanvasY = 24;    // 查看画布顶（= PageChrome::kBarH）

    // 语义标签（工单 46/54 单一事实源；两视图各一处常量，随视图切换经
    // chrome_.SetKeySemantics 呈现）：列表=B/K 选项、KEY 双击查看、KEY 长按删除；
    // 查看=B/K 翻页、KEY 长按适配、KEY 双击抖动。
    static constexpr KeySemantics kSemList{
        /*lead=*/"B/K sel", /*boot_long=*/"menu", /*user_long=*/"del",
        /*boot_double=*/nullptr, /*user_double=*/"view", /*tail=*/nullptr};
    static constexpr KeySemantics kSemViewer{
        /*lead=*/"B/K page", /*boot_long=*/"list", /*user_long=*/"fit",
        /*boot_double=*/nullptr, /*user_double=*/"dither", /*tail=*/nullptr};

    explicit PicsPage(const AppContext& ctx) : ctx_(ctx), chrome_(ctx) { BindRhythm(); }

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "图片浏览"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口
    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23 常驻内存预算：销毁对象树/定时器 + 释放 canvas 与解码缓存
    //（PSRAM 大块渲染缓存）；逻辑状态（视图/选中/偏好）跨重建保持。
    bool Destroy() override;

    // ---- 观测面（模拟器渲染断言/宿主测试用；均为逻辑状态而非内部实现）----
    bool viewer_active() const { return view_ == View::kViewer; }
    int current_index() const { return selected_; }
    size_t item_count() const { return items_.size(); }
    PicFit fit() const { return fit_; }
    PicDither dither_pref() const { return dither_pref_; }
    PicDither dither_effective() const { return dither_effective_; }
    const std::string& viewer_error() const { return viewer_error_; }
    const std::string& list_status() const { return list_status_; }
    uint32_t last_decode_ms() const { return last_decode_ms_; }
    uint32_t last_render_ms() const { return last_render_ms_; }

private:
    enum class View : uint8_t { kList, kViewer };

    void BindRhythm();
    void ShowView(View v);
    void RescanList();
    void RefreshList();
    void DeleteSelected();
    void OpenViewer();
    void ExitViewer();
    void LoadAndRender();    // 解码（缓存命中则跳过）+ RenderPipeline + 信息行
    void RenderPipeline();   // 几何→缩放灰度→分类→抖动→canvas（cached_ 有效时）
    void WriteCanvas(const PicGeometry& g);
    void FillCanvasBlack();
    void SetViewerError(const std::string& message);
    void UpdateViewerInfo();
    void SetLabelIfChanged(lv_obj_t* label, const char* text);
    uint32_t NowMs() const;
    static void BlinkTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=标题）+ 5×7 提示行（随视图切换）

    // ---- 逻辑状态（构造函数初始化，跨 Destroy/重建保持）----
    std::vector<std::string> items_;   // 文件名列表（List() 快照，升序）
    int selected_ = 0;
    View view_ = View::kList;
    PicFit fit_ = PicFit::kContain;         // KEY 长按切换
    PicDither dither_pref_ = PicDither::kAuto;  // KEY 双击循环 auto→Floyd→Bayer

    // ---- 渲染缓存（Destroy 释放；PSRAM 大块）----
    PicDecoded cached_;            // 当前查看图的 RGB888 解码产物
    std::string cached_name_;      // cached_ 对应的文件名（换图判定）
    bool cached_valid_ = false;
    std::vector<uint8_t> gray_;    // 缩放灰度/抖动输出（原地复用）
    std::vector<int32_t> fs_scratch_;  // Floyd 双行误差缓冲
    std::vector<uint8_t> canvas_buf_;  // canvas RGB565 像素（含 stride 对齐）
    int canvas_stride_ = 0;

    PicDither dither_effective_ = PicDither::kAuto;  // auto 解析结果（信息行）
    std::string viewer_error_;   // 非空 = 查看视图错误态（损坏/超大/内存不足）
    std::string list_status_;    // 列表状态行文案（provider StatusMessage 等）
    std::string status_override_;  // 一次性状态（删除失败等，显示后清空）
    uint32_t last_decode_ms_ = 0;  // 性能记录（真机串口日志/模拟器断言）
    uint32_t last_render_ms_ = 0;

    // ---- 视图对象树（Build 创建，Destroy 销毁；指针置空）----
    lv_obj_t* root_ = nullptr;
    lv_obj_t* list_root_ = nullptr;
    std::array<lv_obj_t*, kListRows> row_labels_{};
    lv_obj_t* list_status_label_ = nullptr;
    lv_obj_t* viewer_root_ = nullptr;
    lv_obj_t* canvas_ = nullptr;
    lv_obj_t* viewer_info_ = nullptr;
    lv_obj_t* viewer_mode_ = nullptr;
    lv_obj_t* viewer_error_label_ = nullptr;
    PageTickTimer blink_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）
    DeleteRhythm rhythm_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_PICS_PAGE_H
