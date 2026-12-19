#ifndef RLCD_UI_APPS_HOME_COMBINATION_H
#define RLCD_UI_APPS_HOME_COMBINATION_H

#include <lvgl.h>

#include <cstddef>
#include <string>
#include <vector>

#include "ui/apps/face_view.h"
#include "ui/apps/home_model.h"

namespace rlcd_ui {

// ==================== 主页中央区"组合"架构（工单 43） ====================
//
// 中央区 = 可替换"组合（combination）"：一个组合 = 中央区两列内容的完整
// 呈现方案（控件构建 + 数据刷新 + 销毁）。主页框架（home_page）只负责
// a 时钟带 / b2 状态行 / b1 提示行 + 规则引擎选型，中央区整体委托给
// 注册表中选出的组合。
//
// 新增组合三步（详见 ui/README §2.18"如何新增组合"）：
// 1. 继承 HomeCombination 实现 Build/Update/Destroy（几何自 Combo1Geometry
//    同款 mode 两档纪律，或自定义）；
// 2. HomePage 构造处 Register 进组合注册表；
// 3. 规则引擎：内置优先级层直接可用（mode 语义通用），或扩 HomeRuleParams
//    参数层指定默认组合。框架（home_page/规则引擎）零改动。
//
// 线程/锁契约同页面（ui/README §2.1/§2.2）：UI 线程调用，绝不自锁；
// Update 的数据全部来自页面组装的只读缓存快照（HomeCenterData）。

// 中央区数据快照（HomePage 每 tick 组装；组合只消费不取数——单一取数点纪律）
struct HomeCenterData {
    HomeCenterMode mode = HomeCenterMode::kDefault;

    // ---- 左列（对话）----
    std::string emotion;       // ChatFeed 情绪名（""/未知 → neutral 脸）
    std::string status_text;   // ChatViewModel::StateText（聆听中... 等）
    std::string emotion_text;  // ChatViewModel::EmotionText（中文情绪）
    std::string transcript;    // 对话文字（ComposeTranscript 保尾窗口；空 = 无）

    // ---- 右列（日程：最近 3 条，1 小时内反白——IsImminent 复用）----
    std::string schedule_lines[3];   // 空串 = 该位无条目（隐藏行）
    bool schedule_imminent[3] = {false, false, false};
    bool schedule_empty = true;      // 全部无 → 显示"暂无日程"

    // ---- 右列（备忘：未完成项，行数随 mode，见 Combo1Geometry）----
    std::vector<std::string> memo_lines;  // 已格式化（FormatHomeLine）；空 = 无
    size_t memo_overflow = 0;             // 溢出条数（"+N" 汇总行）
};

// 组合接口（中央区呈现方案）
class HomeCombination {
public:
    virtual ~HomeCombination() = default;
    // 注册表键（规则引擎 decision.combination_id 查找；进程生命周期稳定字面量）
    virtual const char* Id() const = 0;
    // 在中央区容器下建全部控件。region = 页面建好的中央区（x0..399，
    // y=kChatBandH+1..kCenterBottom，透明）；空闲态上半部被时钟带 widgets
    // 让位（组合按 Combo1Geometry::CenterTop(mode) 摆放内容，不越界）。
    // Build 可重入（Destroy 后重建，工单 23 契约）；根容器初始态由组合自管。
    virtual void Build(lv_obj_t* region) = 0;
    // 刷新（页面 250ms 轮询 + 1Hz 兜底调用）：mode 变化 → 重摆几何；
    // 文本"变化才写"（1-bit 屏脏区纪律）。
    virtual void Update(const HomeCenterData& data) = 0;
    // 销毁：删对象树 + 复位指针 + 清"变化才写"缓存（工单 23 契约）。
    virtual void Destroy() = 0;
};

// 组合注册表（页面持有；运行期只增不减，与 PageRegistry 同款纪律）
class HomeCombinationRegistry {
public:
    // 注册（id 去重：重复注册返回 false，首个胜出）
    bool Register(HomeCombination* combo);
    HomeCombination* Find(const char* id) const;
    size_t Count() const { return combos_.size(); }
    HomeCombination* At(size_t index) const;

private:
    std::vector<HomeCombination*> combos_;
};

// ==================== 组合 1（dashboard，本轮唯一交付组合） ====================
//
// 左列：AI 头像（Grok 风表情，空闲 64px / 对话 96px）+ 对话态的状态/情绪
// 文本 + 对话文字滚动区；空闲态 = 小头像无文字（工单 43 c 区规格）。
// 右列：日程（最近 3 条，imminent 反白）+ 备忘（未完成项，空闲 2 行 /
// 对话 5 行 + "+N" 溢出汇总）；两态行数不同但语义与顺序不变（Q6-A）。
class HomeComboDashboard : public HomeCombination {
public:
    const char* Id() const override { return kHomeComboDashboard; }
    void Build(lv_obj_t* region) override;
    void Update(const HomeCenterData& data) override;
    void Destroy() override;

    // 观测面（渲染断言/截图工具）
    bool chat_mode() const { return chat_mode_; }
    const std::string& transcript_text() const { return last_transcript_; }
    const std::string& emotion() const { return face_.emotion(); }
    int scroll_top() const;                                  // 对话文字滚动偏移
    const std::string& schedule_line(size_t i) const;        // 越界 → 静态空串
    const std::string& memo_line(size_t i) const;
    bool schedule_row_inverted(size_t i) const {             // imminent 反白态
        return i < Combo1Geometry::kScheduleRows && last_sched_imm_[i];
    }

    // 对话文字手动翻页（主页 OnKey 转发；chat_page 同款 scroll_to_y 语义）
    static constexpr int kScrollPagePx = 40;
    void ScrollPage(int delta_px);

private:
    void ApplyGeometry(bool chat_mode);   // mode 档位切换：全部控件重摆（零创建销毁）
    void RefreshLeft(const HomeCenterData& data);
    void RefreshRight(const HomeCenterData& data);

    lv_obj_t* region_ = nullptr;   // 中央区容器（页面持有，组合不自删）

    // 左列
    FaceView face_;
    lv_obj_t* status_label_ = nullptr;
    lv_obj_t* emotion_label_ = nullptr;
    lv_obj_t* transcript_cont_ = nullptr;
    lv_obj_t* transcript_label_ = nullptr;

    // 右列（表头 + 行池 + 空态/溢出汇总）
    lv_obj_t* sched_header_ = nullptr;
    lv_obj_t* sched_rows_[Combo1Geometry::kScheduleRows] = {};
    lv_obj_t* sched_empty_ = nullptr;
    lv_obj_t* memo_header_ = nullptr;
    lv_obj_t* memo_rows_[Combo1Geometry::kMemoRowsChat] = {};
    lv_obj_t* memo_overflow_ = nullptr;

    bool chat_mode_ = false;
    // "变化才写"渲染缓存（Destroy 必清，工单 23 契约）
    std::string last_status_, last_emotion_text_, last_transcript_;
    std::string last_sched_[Combo1Geometry::kScheduleRows];
    bool last_sched_imm_[Combo1Geometry::kScheduleRows] = {};
    bool last_sched_empty_ = true;
    std::string last_memo_[Combo1Geometry::kMemoRowsChat];
    std::string last_memo_overflow_text_;
    bool follow_bottom_ = true;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HOME_COMBINATION_H
