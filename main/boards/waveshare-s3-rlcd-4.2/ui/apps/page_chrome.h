#ifndef RLCD_UI_APPS_PAGE_CHROME_H
#define RLCD_UI_APPS_PAGE_CHROME_H

#include <lvgl.h>

#include <cstdint>
#include <string>

#include "ui/framework/app_context.h"
#include "ui/framework/key_semantics.h"
#include "ui/apps/battery_cache.h"  // 工单 51 延后项 1：电量 10s 缓存共享件

namespace rlcd_ui {

// PageChrome（工单 46）：页面共享的"顶部反色状态栏 + 底部 5×7 英文按键提示行"。
//
// 设计目标（工单 46 交付物 1）——把主菜单状态栏（工单 35）抽成全页面统一组件：
// - **顶部反色状态栏**：相对主菜单状态栏配色反转（主菜单=黑底白字，chrome=白底黑字），
//   三区数据同源：左=时间+日期 / 中=SHTC3 温湿度 / 右=WiFi 图标 + 电池图标 + 电量%
//   （充电时电池图标内嵌闪电）。数据全部只读服务缓存（ClockProvider/EnvSensorProvider/
//   BatteryProvider/SystemControl），遵守 ui/README §2.2 锁纪律（getter 永不阻塞）。
//   分钟级局部刷新：文本"变化才写"、图标"档位变化才换 src"（1-bit 屏每个脏区都触发
//   整屏推送，避免无谓刷新）。
// - **底部提示行**：5×7 单像素笔画 ASCII 字体（工单 35 资产 font_hint_5x7），每页声明
//   自己的键位文案常量（单处常量，改一处即全局生效）。贴底 y289，与主菜单/月历/日视图同款。
//   文案分段一律**双空格**分隔、不用逗号（全仓规则见 ui/README §2.18；5×7 字体
//   adv 6px，400px 宽 ≤66 字符，LONG_CLIP 不截断的预算按此核算）。
//
// **可配置性**（下游工单 43/44/45 消费；不做成铁板一块）：
// - 中区内容每页可定制：默认 kEnv（温湿度），SetCenterMode(kCustom)+SetCenterText 放任意
//   文案（工单 44 天气页放"城市 + 实况"）；
// - 整条状态栏可隐藏：SetBarVisible(false)（工单 43 主页自定义布局）；提示行同理；
// - 高度/位置常量统一（kBarH/kHintY/kContentTop/kContentBottom），页面据此让位布局。
//
// 依赖层次：本组件在 apps 层（依赖 <lvgl.h> + framework/services），与 page_tick_timer.h
// 同层同理（framework 不碰 LVGL）。真机与模拟器共用同一份源码。
//
// 集成模式（页面持有 PageChrome 成员）：
// ```cpp
// // 头文件：static constexpr const char* kHintText = "...";  PageChrome chrome_;
// // 构造：chrome_(ctx)
// void Build(lv_obj_t* parent) override {
//     root_ = ...(黑底 400×300);
//     ...(页面内容，布局落在 [PageChrome::kContentTop, PageChrome::kContentBottom));
//     chrome_.Build(root_, kHintText);   // **最后调用**：状态栏/提示行盖在内容之上
// }
// void OnRedraw() override { chrome_.Refresh(); /* 页面自身周期刷新 */ }
// bool Destroy() override { /* 删 root_ 树 */ chrome_.Destroy(); return true; }
// ```
class PageChrome {
public:
    // ===== 统一几何常量（400×300 屏；全部接入 chrome 的页面共用，保证视觉一致）=====
    static constexpr int kBarH = 24;            // 顶部反色状态栏高度（y0..23；容纳 24px 图标）
    static constexpr int kHintY = 289;          // 底部提示行顶（与 menu/calendar/dayview 一致）
    static constexpr int kHintH = 11;           // 提示行高（289..299，字形 7 行 + 余量）
    static constexpr int kContentTop = kBarH;   // 页面内容区起始 y（状态栏让位后）
    static constexpr int kContentBottom = kHintY;  // 页面内容区结束 y（提示行上方，不含）
    static constexpr int kContentH = kContentBottom - kContentTop;  // 可用内容高（265）

    // 归属行文案（工单 59 R4，用户二次批注裁决原话："文字就保留By QWeather放到
    // 屏幕右下角跟快捷键提示放一行，贴着屏幕下边缘用当前字号显示"）。静态字面
    // 文案——合规偏差落档（票 59 Comments，用户 2026-12-27 裁决接受）：屏上品牌名
    // ≠ metadata.attributions 数组内容（现网实证为归因 URL，59 Phase D 日志），
    // 条款"完整展示数组内容"偏差由"特殊设备例外"协商待办兜底（不阻塞关单）。
    // 显示门控 = 页面渲染 QWeather 数据 && attributions 非空（SetAttributionVisible；
    // 归因触发语义保留——无归因数据（AI 覆盖写入）不 false attribution）。
    static constexpr const char* kAttributionText = "By QWeather";

    // 状态栏中区内容模式（默认温湿度；工单 44 天气页定制"城市+实况"）
    enum class Center : uint8_t {
        kEnv,     // SHTC3 温湿度（默认）
        kCustom,  // 页面自定义文案（SetCenterText）
    };

    explicit PageChrome(const AppContext& ctx) : ctx_(ctx) {}

    // 在页面根容器下构建状态栏 + 提示行。hint_text = 本页键位文案（单处常量）。
    // 约定：页面在自己 Build() 的**最后**调用本方法——状态栏/提示行盖在页面内容之上
    //（worldclock 地图铺到 y0、settings 信息视图全屏覆盖等场景需要状态栏在最上层）。
    void Build(lv_obj_t* page_root, const char* hint_text);

    // 语义标签版构建（工单 54 单一事实源，chrome 页面一律走本重载）：
    // 提示行 = ComposeHintLine(sem) 拼装，同时把 sem Publish 进 KeySemanticsBoard
    //（KeyFeedbackOverlay 的长按/双击文字牌同源消费）。页面只声明 KeySemantics
    // 常量——提示行与文字牌两处永不同漂移（审计断言 test_framework §27 /
    // sim render §22：board 取词大写 == 文字牌；composed == 提示行渲染文本）。
    void Build(lv_obj_t* page_root, const char* page_id, const KeySemantics& sem);

    // 页面 Destroy 钩子：对象树已随页面 root 级联销毁，这里只复位控件指针与
    // "变化才写"渲染缓存（配置项 center_mode_/center_custom_ 是逻辑态，跨重建保持）。
    void Destroy();

    // 1Hz 刷新（页面 OnRedraw 调用）：三区状态栏文本变化才写 + 电量 10s 缓存 +
    // WiFi/电池图标档位变化才换 src。持显示锁上下文只读服务缓存（§2.2）。
    void Refresh();

    // ===== 可配置面（下游工单消费）=====
    void SetBarVisible(bool visible);    // 工单 43：主页可整条隐藏状态栏
    void SetHintVisible(bool visible);
    void SetCenterMode(Center mode);     // 默认 kEnv
    void SetCenterText(const char* text);  // kCustom 模式的中区文案（工单 44：城市+实况）
    // 动态更新提示行文案（多视图页用：music 列表/播放/推流三视图键位不同）。
    // 单视图页在 Build 时一次性传入 kHintText 即可，无需调用本方法。
    void SetHintText(const char* text);
    // 归属行显隐（工单 59 R4）：逻辑态跨 Build/Destroy 保持（center_mode_ 同款），
    // 未变短路不制造脏区（页面 1Hz Refresh 内调用安全——"文本不变不写"纪律的
    // 显隐版）。仅渲染 QWeather 数据的页面在数据态开启（home/weather，条款
    // "归因随数据视图"语义；范围裁决与全页 hint 几何盘点见票 59 Comments）。
    void SetAttributionVisible(bool visible);
    // 语义标签版视图切换（工单 54）：Publish 进 KeySemanticsBoard + 提示行
    // 同源拼装一步到位（替换多视图页的 SetHintText 调用点）。
    void SetKeySemantics(const char* page_id, const KeySemantics& sem);
    const KeySemantics& key_semantics() const { return sem_; }

    // ===== 测试/验收观测面（外部行为，不断言内部实现）=====
    bool bar_visible() const;
    bool hint_visible() const;
    bool attribution_visible() const { return attribution_visible_; }  // 工单 59 R4 逻辑态
    const std::string& hint_text() const { return hint_text_; }
    const std::string& left_text() const { return left_cache_; }    // 时间+日期
    const std::string& center_text() const { return center_cache_; }// 温湿度/自定义
    const std::string& right_text() const { return right_cache_; }  // 电池 % 文本
    int wifi_level() const { return wifi_level_rendered_; }         // 0=off 1=low 2=good（-1=未渲染）
    int battery_percent() const { return battery_cache_.level(); }  // 0..100；负=未知（-2 未采样）
    bool charging() const { return battery_cache_.charging(); }

private:
    void RefreshLeft();
    void RefreshCenter();
    void RefreshRight();
    // "文本变化才写" = ui/apps/label_util.h SetLabelIfChanged（工单 51 延后项 2：
    // 原本页 static 版与 home_page SetTextIfChanged 收敛为共享件，调用形态不变）

    AppContext ctx_;

    // 顶部反色状态栏（白底黑字黑图标）
    lv_obj_t* bar_ = nullptr;          // 白底容器（400×kBarH）
    lv_obj_t* left_label_ = nullptr;   // 左：时间+日期
    lv_obj_t* center_label_ = nullptr; // 中：温湿度 / 自定义
    lv_obj_t* wifi_img_ = nullptr;     // 右：WiFi 图标（off/low/good 三态）
    lv_obj_t* batt_img_ = nullptr;     // 右：电池图标（低/中/满/充电）
    lv_obj_t* right_label_ = nullptr;  // 右：电池 % 文本
    // 底部提示行（5×7，白字黑底）
    lv_obj_t* hint_label_ = nullptr;
    // 归属行（工单 59 R4）：提示带右端右对齐静态文案，与 hint 同几何
    //（y=kHintY/h=kHintH/font_hint_5x7 → 基线天然对齐）；右缘 x394 与头部更新戳
    // 同右缘纪律；ink x328..393（11 字符 adv 6px）
    lv_obj_t* attribution_label_ = nullptr;

    // 配置（逻辑态，跨 Destroy/重建保持）
    Center center_mode_ = Center::kEnv;
    std::string center_custom_;
    std::string hint_text_;
    bool attribution_visible_ = false;  // 工单 59 R4 归属行显隐（数据态门控由页面驱动）
    KeySemantics sem_;  // 工单 54：本页当前视图语义标签（单一事实源快照）

    // "变化才写"渲染缓存（视图态，Destroy 复位）
    std::string left_cache_, center_cache_, right_cache_;
    int wifi_level_rendered_ = -1;  // 上次渲染的 WiFi 档位（避免每帧重设 src）
    int batt_icon_rendered_ = -1;   // 上次渲染的电池图标档位

    // 电量 10s 采样缓存（工单 51 延后项 1：三份同款拷贝收敛为共享件）
    BatteryCache battery_cache_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_PAGE_CHROME_H
