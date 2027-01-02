// Web 配置框架页实现（工单 08）。布局/键位契约见 webcfg_page.h 头注释。
// 字体复用固件已链接的 font_uni16_global（体积零增长，与 settings/menu 同款）。
#include "ui/apps/webcfg_page.h"

#include <cstdio>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B2

namespace rlcd_ui {
namespace {

// QR 白底静区容器（可扫描性依赖亮底边框；1-bit 阈值管线下白色即亮模块）。
// 工单 31 静区修正：lv_qrcode 画布不含静区，环宽 = (kQrBoxSize-kQrSize)/2；
// ISO/IEC 18004 要求 ≥4 模块。
// 工单 60 几何复核（QR 内容自裸 URL 变为带 token 的扫码 URL）：
//   裸地址 "http://<ipv4>/" ≤23B；扫码串 = 裸 + "?t=" + 12 hex ≤ 38B
//   → ECC M 最小可容版本恒为 **v3**（29×29 模块，容量 42B；v2 只有 26B 装不下）。
//   lv_qrcode 的 scale = 画布/模块数 整数除法 = 125/29 = **4px**，居中余量
//   (125-116)/2 = 4px（画布内亮色，计入静区）→ 静区合计 (20+4)/4 = **6 模块** ≥4 ✓。
//   token 取 12 hex 而非 16 正是为守住 v3：16 hex 会把最坏 IP（15 字符）顶到
//   42B 容量边界（零余量），再长即跌到 v4 → 模块 3px，反射屏可扫性余量变薄。
//   形态断言（真机 token 每次不同 → 字节不可复现）：宿主
//   WebConfigModel::QrGeometryFor 覆盖整条长度包络 + sim/tests/verify_qr.py
//   版本无关化（模块 uniform / 静区 / 独立基准矩阵 / OpenCV 解码还原）。
// （旧几何 150px/模块 6px + 环 9px = 1.5 模块，低于规范，为走查 C 组次生缺陷；
//   主缺陷 = CONFIG_LV_USE_QRCODE 未持久化，QR 整段被编译裁掉，见工单 31 归因。）
constexpr int kQrBoxX = 16;
constexpr int kQrBoxY = 52;
constexpr int kQrBoxSize = 165;
constexpr int kQrSize = 125;
constexpr int kRightX = 200;

std::string FormatCountdown(uint32_t seconds) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u:%02u",
                  static_cast<unsigned>(seconds / 60),
                  static_cast<unsigned>(seconds % 60));
    return buf;
}

}  // namespace

void WebConfigPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    title_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(title_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(title_label_, lv_color_white(), 0);
    lv_obj_set_pos(title_label_, 30, 30);  // 47 R1 行高栅格 y+2  // 工单 46：让位反色状态栏（y0..23）
    lv_label_set_text(title_label_, "Web 配置页");

    // QR 白底静区 + 二维码（LV_USE_QRCODE 未开的构建优雅降级：只留白底框）
    qr_box_ = lv_obj_create(root_);
    lv_obj_set_size(qr_box_, kQrBoxSize, kQrBoxSize);
    lv_obj_set_pos(qr_box_, kQrBoxX, kQrBoxY);
    lv_obj_set_style_bg_opa(qr_box_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(qr_box_, lv_color_white(), 0);
    lv_obj_set_style_border_width(qr_box_, 0, 0);
    lv_obj_set_style_radius(qr_box_, 0, 0);
    lv_obj_set_style_pad_all(qr_box_, (kQrBoxSize - kQrSize) / 2, 0);
    lv_obj_remove_flag(qr_box_, LV_OBJ_FLAG_SCROLLABLE);
#if LV_USE_QRCODE
    qr_ = lv_qrcode_create(qr_box_);
    lv_qrcode_set_size(qr_, kQrSize);
    lv_qrcode_set_dark_color(qr_, lv_color_black());
    lv_qrcode_set_light_color(qr_, lv_color_white());
#endif

    // 右列：访问地址 / URL / 状态 / 倒计时 / 脚注
    url_caption_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(url_caption_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(url_caption_label_, lv_color_white(), 0);
    lv_obj_set_pos(url_caption_label_, kRightX, 58);  // 47 R1 y+2
    lv_label_set_text(url_caption_label_, "手机扫码 / 浏览器打开：");

    url_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(url_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(url_label_, lv_color_white(), 0);
    lv_obj_set_size(url_label_, 190, 48);
    lv_obj_set_pos(url_label_, kRightX, 80);
    lv_label_set_long_mode(url_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(url_label_, "");

    status_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_pos(status_label_, kRightX, 138);  // 47 R1 y+2
    lv_label_set_text(status_label_, "");

    remain_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(remain_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(remain_label_, lv_color_white(), 0);
    lv_obj_set_pos(remain_label_, kRightX, 164);  // 47 R1 y+2
    lv_label_set_text(remain_label_, "");

    note_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(note_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(note_label_, lv_color_white(), 0);
    lv_obj_set_size(note_label_, 190, 48);
    lv_obj_set_pos(note_label_, kRightX, 188);
    lv_label_set_long_mode(note_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note_label_, "");

    // 工单 46：反色状态栏 + 5×7 提示行（最后构建，盖在页面内容之上）
    chrome_.Build(root_, kPageId, kSem);
}

void WebConfigPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    last_error_.clear();
    Refresh();
}

void WebConfigPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁对象树（QR canvas 随树释放；服务本体在宿主，不受影响）。
// url/status 由 OnEnter→Refresh 全量重写；last_remaining_ 是"变化才写"缓存，
// 置回初始值保证重建后倒计时行立即刷新。
bool WebConfigPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    title_label_ = nullptr;
    qr_box_ = nullptr;
    qr_ = nullptr;
    url_caption_label_ = nullptr;
    url_label_ = nullptr;
    status_label_ = nullptr;
    remain_label_ = nullptr;
    note_label_ = nullptr;
    chrome_.Destroy();
    last_error_.clear();
    last_remaining_ = 0xFFFFFFFFu;
    return true;
}

bool WebConfigPage::OnKey(const KeyEvent& key) {
    // KEY 长按 = 开启/关闭服务（本页消费）；其余键不消费 → 全局兜底
    // （BOOT 长按=回主菜单，工单 30；BOOT 双击=ToggleChat）。
    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        ToggleService();
        return true;
    }
    return false;
}

void WebConfigPage::OnRedraw() {
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（文本变化才写）
    // 1Hz：运行态下倒计时跟随；服务被外部关闭（串口 off/超时）时状态行同步
    const bool running = ctx_.webcfg != nullptr && ctx_.webcfg->IsRunning();
    if (running != showing_running_) {
        Refresh();
        return;
    }
    if (running) {
        UpdateRemaining(false);
    }
}

// ---------- 刷新 ----------

void WebConfigPage::Refresh() {
    if (root_ == nullptr) {
        return;
    }
    showing_running_ = ctx_.webcfg != nullptr && ctx_.webcfg->IsRunning();
    url_text_ = ctx_.webcfg != nullptr ? ctx_.webcfg->GetUrl() : "";
    // 工单 60：QR 编码扫码 URL（裸地址 + ?t=<会话 token>）；屏显文本行仍是裸地址
    //（token 不上文本行——屏显可被拍照/肩窥，QR 本就是"扫码才持证"的载体）。
    scan_url_text_ = ctx_.webcfg != nullptr ? ctx_.webcfg->GetScanUrl() : "";
    if (scan_url_text_.empty()) {
        scan_url_text_ = url_text_;  // 服务未提供扫码串时退回裸地址（API 侧全拒）
    }

    if (url_text_.empty()) {
        lv_label_set_text(url_label_, "未连接 WiFi，暂无地址");
        if (qr_box_ != nullptr) {
            lv_obj_add_flag(qr_box_, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_label_set_text(url_label_, url_text_.c_str());
        if (qr_box_ != nullptr) {
            lv_obj_remove_flag(qr_box_, LV_OBJ_FLAG_HIDDEN);
        }
#if LV_USE_QRCODE
        if (qr_ != nullptr) {
            lv_qrcode_update(qr_, scan_url_text_.data(),
                             static_cast<uint32_t>(scan_url_text_.size()));
        }
#endif
    }

    if (showing_running_) {
        last_error_.clear();
        status_text_ = "● 服务运行中";
    } else if (!last_error_.empty()) {
        status_text_ = last_error_;
    } else {
        status_text_ = "○ 服务未运行";
    }
    lv_label_set_text(status_label_, status_text_.c_str());

    const std::string note = ctx_.webcfg != nullptr
                                 ? ctx_.webcfg->GetNote()
                                 : "Web 配置服务不可用";
    lv_label_set_text(note_label_, note.c_str());

    UpdateRemaining(true);
}

void WebConfigPage::UpdateRemaining(bool force) {
    if (remain_label_ == nullptr) {
        return;
    }
    uint32_t remaining = 0;
    if (showing_running_ && ctx_.webcfg != nullptr) {
        remaining = ctx_.webcfg->IdleRemainingSeconds();
    }
    if (!force && remaining == last_remaining_) {
        return;  // 文本不变不写 label（1-bit 屏避免无谓整屏刷新）
    }
    last_remaining_ = remaining;
    if (showing_running_) {
        lv_label_set_text(remain_label_,
                          ("自动关闭剩余 " + FormatCountdown(remaining)).c_str());
    } else {
        lv_label_set_text(remain_label_, "10 分钟无请求自动关闭");
    }
}

void WebConfigPage::StartServiceNow() {
    if (ctx_.webcfg == nullptr) {
        return;
    }
    std::string message;
    if (ctx_.webcfg->Open(&message)) {
        last_error_.clear();
    } else {
        last_error_ = message.empty() ? "启动失败，请稍后重试" : message;
    }
    Refresh();
}

void WebConfigPage::ToggleService() {
    if (ctx_.webcfg == nullptr) {
        status_text_ = "Web 配置服务不可用";
        if (status_label_ != nullptr) {
            lv_label_set_text(status_label_, status_text_.c_str());
        }
        return;
    }
    if (ctx_.webcfg->IsRunning()) {
        last_error_.clear();
        ctx_.webcfg->Close();
        Refresh();
        return;
    }
    // 工单 72：UI 手动开启入口走框架级确认浮框（关闭服务不弹窗）
    const bool dialogue_active = (ctx_.audio != nullptr && ctx_.audio->IsChatActive());
    if (ctx_.confirm != nullptr &&
        DecideWebCfgStart(WebCfgTriggerSource::kUiManual, dialogue_active) ==
            WebCfgStartDecision::kShowConfirmModal) {
        auto req = MakeWebCfgConfirmRequest(
            dialogue_active, [this]() { StartServiceNow(); },
            [this]() {
                last_error_.clear();
                Refresh();
            });
        ctx_.confirm->ShowConfirm(std::move(req));
        return;
    }
    StartServiceNow();
}

}  // namespace rlcd_ui
