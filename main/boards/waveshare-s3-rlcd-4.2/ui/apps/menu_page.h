#ifndef RLCD_UI_APPS_MENU_PAGE_H
#define RLCD_UI_APPS_MENU_PAGE_H

#include <lvgl.h>

#include <string>
#include <vector>

#include "ui/apps/menu_model.h"
#include "ui/apps/battery_cache.h"  // 工单 51 延后项 1：电量 10s 缓存共享件
#include "ui/framework/app_context.h"
#include "ui/framework/key_semantics.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 主菜单页（工单 05 键位/注册表契约 + 工单 35 视觉重做）。
//
// 纵向布局（400×300 反射屏，黑底白字；工单 35 四项需求）：
// ┌────────────────────────────────────────┐ y=0
// │ 14:30 Mon 08    24.5C 60%    ⌒⌒  88%   │ ← 顶部常驻状态栏（0..22，横贯 400px；
// ├────────────────────────────────────────┤   左=时间+日期 / 中=SHTC3 温湿度 /
// │  ┌────┐   ┌══════════┐   ┌────┐        │   右=WiFi 图标+电池%；全栏无中文）
// │  │ ☼  │   ║  ✦ 图标  ║   │ ♫  │        │ ← 滑动排布：黑块内上图标（64px A8 掩模）
// │  │天气│   ║  AI对话  ║   │音乐│        │   下文字；选中卡反白（图标经 recolor 转黑）
// │  └────┘   └══════════┘   └────┘        │   置灰槽位 = 棋盘抖动底 + 黑图标 + "未上线"
// │        ● ● ● ● ▬▬ ● ● ● ● ● ● ●       │ ← 进度点（12 点节距 10px；当前项=圆头胶囊，
// │                                        │   跟随弹簧动画连续移动；网格排布隐藏）
// │         （置灰拒绝提示在此行）           │ ← 16px 状态行（仅拒绝时出现）
// │                                        │
// │    B/K move  Hold K enter  Hold B back │ ← 提示行（5×7 自制点阵字体，单像素笔画，
// └────────────────────────────────────────┘   贴底；Round 2 按用户批注上移 2px，
//                                                字形 7 行落 290..296；文案 = kHintText 单处常量）
// 网格排布——4×3 单元格分页，**仅小图标（32px）不显示文字**（工单 35 验收）；
// 进度点在网格排布隐藏（条目位置由反白格表达；现 12 条目恰一页，分页指示无必要，
// 决策记录见工单 35）。
//
// 弹簧缓动：自写二阶欠阻尼阶跃响应曲线（lv_anim 自定义 path，非 GPL 移植）：
//   s(p) = 1 - e^{-ζθp}·(cos(θ_d·p) + ζ/√(1-ζ²)·sin(θ_d·p))，归一化 s(1)=1
//   ζ=0.5（过冲 ≈18%，一次回弹收敛）、θ=2π×1.3（时长内约 1.3 个自然周期）
// 1-bit 置灰视觉：2×2 棋盘格抖动图块平铺（阈值管线下呈中性灰；半透明混合在
// RGB565→1-bit 阈值化后不可控，故不用 LV_OPA——见工单 05 Comments 记录）。
//
// 图标资产（scripts/generate_menu_icons.py 生成，A8 二值掩模）：大 64×64 配滑动
// 排布、小 32×32 配网格排布；渲染色经 image_recolor 样式（选中反白卡=黑、常态=白、
// 置灰=黑），一套资产两色复用（lv_draw_sw_img.c A8 快速路径 blend color=recolor）。
// 字体复用固件已链接的 font_uni16_global（状态栏/卡片文字）+ 自制 font_hint_5x7
// （scripts/generate_hint_font.py，提示行单像素笔画）。
//
// SRAM 预算（工单 19 硬指标：minimal internal ≥20KB）：LVGL 小对象在
// CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048 规则下全落内部 RAM，故菜单**只构建当前
// 排布的控件**（滑动卡 12×5 对象 / 网格 12×3 对象二选一），切换排布时销毁另一套
// 释放内存；工单 35 起位置信息由进度点表达（点行静态图 1 对象 + 胶囊 1 对象，
// 取代工单 05 的右上计数文本；状态栏常驻 5 对象两排布共享）。
//
// 键位（spec 终稿 + 工单 05 决策，工单 35 零改动）：
// - BOOT 短按 = 下一项、KEY 短按 = 上一项（两端环绕，循环浏览）；
// - KEY 长按 = 进入选中 App（NavRouter::NavigateTo）；置灰槽位进入被拒 + 底部提示；
// - BOOT 长按 = 本页不消费 → 路由全局兜底回主菜单（工单 30 修订终稿：ExecuteHome
//   直达 menu 并清空返回栈；主菜单即根页面，幂等无操作，不吞键）；
// - BOOT 双击 = 不消费 → 全局兜底 ToggleChat（AI 对话）；KEY 双击 = 预留。
//
// 菜单项来自 PageRegistry（MenuModel 生成：spec 9 槽位 + 注册表追加页），
// 新 App 注册后 Reload 自动点亮对应槽位（工单 05 验收）；未配图标的新页面回退
// 通用四宫格图标（ui_img_menu_app）。
class MenuPage : public Page {
public:
    static constexpr const char* kPageId = "menu";

    // 弹簧动画时长（滑动排布）。阻尼/过冲参数见 .cc SpringCurve（ζ=0.5，过冲≈18%）。
    static constexpr uint32_t kSpringDurationMs = 480;

    // 滑动排布几何：卡片 132×190，节距 148（选中卡中心对屏宽中点；工单 35 加高
    // 容纳上图标下文字，节距/宽不变 → StripXFor 契约与工单 05 一致）
    static constexpr int kCardW = 132;
    static constexpr int kCardH = 190;
    static constexpr int kCardPitch = 148;
    // 网格排布几何：4×3 = 12 格/页，格 90×70（工单 35：仅小图标无文字）
    static constexpr int kGridCols = 4;
    static constexpr int kGridRows = 3;
    static constexpr int kGridPerPage = kGridCols * kGridRows;

    // 工单 35 纵向布局常量（头注释示意图对位）
    static constexpr int kStatusBarH = 23;   // 状态栏 0..22（16px 文字 y=2）
    static constexpr int kSlideY = 26;       // 滑动视口顶（卡 26..216）
    static constexpr int kGridY = 28;        // 网格首行顶（行节距 78）
    static constexpr int kDotsY = 232;       // 进度点行顶（4px 高）
    static constexpr int kStatusY = 256;     // 拒绝提示行顶（16px）
    static constexpr int kHintY = 289;       // 提示行顶（Round 2 用户批注：291→289 上移
                                             // 2px；字形 7 行落 290..296，底边距 3px）
    // 进度点几何（与 ui_img_menu_dots 资产 114×4 对位：12 点节距 10px）
    static constexpr int kDotPitch = 10;
    static constexpr int kDotFirstCx = 145;  // 0 号点中心 x（点行图左缘 = 143）
    static constexpr int kCapsuleW = 12;     // 当前项胶囊宽（圆头短线）

    // 语义标签（工单 35 用户定稿文案 / 工单 54 单一事实源：提示行由
    // ComposeHintLine 拼装，长按文字牌同源取词——改这里即两处全局生效）
    static constexpr KeySemantics kSem{
        /*lead=*/"B/K move", /*boot_long=*/"back", /*user_long=*/"enter",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    // registry 供 MenuModel 生成条目（宿主壳/模拟器各传自己的注册表实例）。
    MenuPage(const AppContext& ctx, PageRegistry* registry)
        : ctx_(ctx), model_(registry, ctx.settings) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "主菜单"; }

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    // 工单 23：销毁对象树 + 停弹簧动画 + 复位排布懒构建标志（重建走 ApplyLayout）。
    bool Destroy() override;
    // 工单 35：1Hz 宿主重绘 → 状态栏三区刷新（时钟/温湿度/电量 10s 缓存/WiFi 图标）
    void OnRedraw() override;

    // 控制面 `menuview slide|grid` 的 UI 线程落点：重读设置并即时切换排布。
    // 只允许 UI 线程调用（真机经 UiRouter::PostTask 投递，模拟器主循环直调）。
    void ReloadLayoutFromSettings();

    // ===== 测试/验收观测面（外部行为） =====
    const MenuModel& model() const { return model_; }
    int reject_count() const { return reject_count_; }   // 置灰槽位进入被拒次数
    int strip_x() const;                                 // 滑动条当前位置（动画可观测）
    bool slide_anim_running() const;                     // 弹簧动画进行中
    int dot_capsule_x() const { return dot_capsule_x_; } // 进度胶囊左缘 x（连续可观测）
    bool dots_visible() const;                           // 进度点组可见性（网格排布隐藏）
    std::string status_left() const;                     // 状态栏三区文本（工单 35 断言用）
    std::string status_mid() const;
    std::string status_right() const;

private:
    struct CardRefs {
        lv_obj_t* obj = nullptr;
        lv_obj_t* icon = nullptr;   // A8 掩模大图（recolor 着色）
        lv_obj_t* title = nullptr;
        lv_obj_t* sub = nullptr;    // "未上线"（置灰槽位）
        lv_obj_t* checker = nullptr;  // 棋盘抖动填充（1-bit 置灰视觉）
    };
    struct CellRefs {
        lv_obj_t* obj = nullptr;
        lv_obj_t* icon = nullptr;   // A8 掩模小图（网格无文字，工单 35）
        lv_obj_t* checker = nullptr;
    };

    void RebuildActiveLayout();     // 按 model 重建当前排布的卡片/网格单元
    void BuildSlideEntries();       // 懒构建滑动卡片（仅滑动排布活动时存在）
    void BuildGridEntries();        // 懒构建网格单元（仅网格排布活动时存在）
    void DestroySlideEntries();     // 切走时销毁释放（SRAM 预算，工单 19 指标）
    void DestroyGridEntries();
    void ApplyLayout();             // 按 model.layout() 切换两套排布的可见性与刷新
    void OnSelectionMoved();        // 短按导航后：滑动=弹簧动画，网格=翻页刷新
    void AnimateStripTo(int selected);
    void RefreshSlideSelection();   // 卡片样式（图标 recolor）+ 计数
    void RefreshGridPage();         // 网格单元样式（图标 recolor）
    void RefreshStatusBar();        // 工单 35：状态栏三区 + WiFi 图标
    void UpdateDotCapsule(int strip_x);  // 进度胶囊跟随滑动条连续落位
    void ShowReject();              // 置灰槽位拒绝提示（+ reject_count_）
    void ClearStatus();
    int StripXFor(int selected) const { return 200 - (selected * kCardPitch + kCardW / 2); }

    static void StripAnimCb(void* page, int32_t value);
    static int32_t SpringPathCb(const lv_anim_t* anim);
    static const lv_image_dsc_t* CheckerDsc();

    AppContext ctx_;
    MenuModel model_;
    int reject_count_ = 0;
    size_t built_count_ = 0;  // RebuildEntries 时的条目数（Reload 后变化才重建）
    int dot_capsule_x_ = 0;   // 进度胶囊左缘（观测面）
    // 状态栏电量缓存（工单 51 延后项 1：BatteryProvider 10s 契约共享件）
    BatteryCache battery_cache_;

    lv_obj_t* root_ = nullptr;
    // 工单 35 常驻状态栏（两排布共享）
    lv_obj_t* sbar_left_ = nullptr;   // 时间+日期（英文/数字）
    lv_obj_t* sbar_mid_ = nullptr;    // SHTC3 温湿度
    lv_obj_t* sbar_right_ = nullptr;  // 电池 %
    lv_obj_t* sbar_wifi_ = nullptr;   // WiFi 图标（on/off 两态 A8）
    lv_obj_t* hint_label_ = nullptr;  // 底部提示行（5×7 字体）
    lv_obj_t* status_label_ = nullptr;
    // 滑动排布
    lv_obj_t* slide_view_ = nullptr;
    lv_obj_t* strip_ = nullptr;
    lv_obj_t* dots_img_ = nullptr;    // 进度点行静态图（12 点）
    lv_obj_t* dot_capsule_ = nullptr; // 当前项胶囊（连续移动）
    std::vector<CardRefs> cards_;
    bool slide_built_ = false;
    // 网格排布
    lv_obj_t* grid_root_ = nullptr;
    std::vector<CellRefs> cells_;
    bool grid_built_ = false;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MENU_PAGE_H
