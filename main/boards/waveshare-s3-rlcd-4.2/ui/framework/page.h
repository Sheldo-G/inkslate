#ifndef RLCD_UI_FRAMEWORK_PAGE_H
#define RLCD_UI_FRAMEWORK_PAGE_H

#include "ui/framework/key_event.h"

// 框架头不 include <lvgl.h>：Page 接口只需要 lv_obj_t 指针类型。
// LVGL 9 的定义是 `typedef struct _lv_obj_t lv_obj_t;`（lv_types.h），
// C++ 允许重复 typedef 同一类型，页面 .cc 里 include <lvgl.h> 不冲突。
// 收益：框架核心（注册表/路由）可完全脱离 LVGL 在宿主端编译测试。
typedef struct _lv_obj_t lv_obj_t;

namespace rlcd_ui {

// 页面（App）生命周期接口。
//
// 线程/锁约定（硬性契约，见 spec"架构与接缝"）：
// - 所有生命周期函数由 UiRouter 在 UI 线程调用；真机侧宿主壳已持显示锁
//   （DisplayLockGuard / lvgl_port 锁）后才调用到这里。
// - 页面实现内部绝不自锁，也绝不从其他线程直接调 LVGL；
//   跨线程更新一律经 NavRouter 投递（PostKey/NavigateTo 均为投递语义）。
//
// 可见性约定：
// - Build() 在页面被激活时惰性调用（工单 23 起可重入：常驻预算驱逐后重进会重建）：
//   在 parent 下创建本页面根容器与全部控件，创建后根容器应处于 HIDDEN
//   （避免与激活前的画面闪叠）；
// - OnEnter() 必须让本页面根容器可见（并刷新一次数据）；
// - OnLeave() 必须隐藏本页面根容器；
// - Destroy()（可选覆写）销毁整棵对象树释放常驻内存，默认不支持销毁。
// 框架自身不调用任何 LVGL API，可见性完全由页面自己管理。
class Page {
public:
    virtual ~Page() = default;

    // 唯一标识：注册名 / 导航目标 / 语音与串口命令参数（如 "hello"、"weather"）。
    // 返回指针须为进程生命周期稳定的字符串字面量。
    virtual const char* Id() const = 0;

    // 主菜单显示名（工单 06 主菜单使用）。
    virtual const char* Title() const = 0;

    // 首次激活时调用：在 parent 下构建本页全部控件（根容器初始 HIDDEN）。
    // 工单 23 起 Build 可重入：页面被 Destroy() 回收后再次激活时会重新 Build，
    // 实现不得假设"一生只调一次"（逻辑状态初始化放构造函数或容忍重置）。
    virtual void Build(lv_obj_t* parent) { (void)parent; }

    // 页面成为当前页：显示根容器并刷新数据。
    virtual void OnEnter() {}

    // 页面让出当前页：隐藏根容器（可顺带停掉页内动画/定时器）。
    virtual void OnLeave() {}

    // 常驻内存预算（工单 23）：销毁 Build() 建立的整棵 LVGL 对象树及关联资源
    // （页内 lv_timer/动画），并把缓存的控件指针全部置空、清空"文本变化才写"
    // 类渲染缓存——之后必须支持再次 Build()（可重入）。
    //
    // 契约：
    // - 仅由 UiRouter 在 UI 线程 + 调用方持显示锁时调用（OnLeave 之后）；
    // - 只清"视图"；逻辑/业务状态归页面成员自持（重进后由 OnEnter 决定复位或沿用）；
    // - 返回 true = 已销毁（路由将其移出常驻集，下次激活重新 Build）；
    // - 返回 false（默认实现）= 不支持销毁 → 页面永久驻留，行为与工单 23 前
    //   完全一致（向后兼容：未覆写的页面零改动、零风险）。
    virtual bool Destroy() { return false; }

    // 按键分发：仅当前页面收到。返回 true = 已消费（工单 04 起，未消费的
    // 事件将由路由做全局兜底语义，如 BOOT 长按返回）。
    virtual bool OnKey(const KeyEvent& key) {
        (void)key;
        return false;
    }

    // 宿主驱动的重绘提示：真机由 DataUpdateTask 以 1Hz（省电 0.2Hz）投递，
    // 模拟器由主循环驱动。页面用它刷新时钟/运行时长等周期内容。
    // 数据到达类更新（如天气刷新完成）不依赖此通道，由服务接口回调驱动。
    virtual void OnRedraw() {}
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_PAGE_H
