// 图片浏览页实现（工单 17）。布局/键位/管线契约见 pics_page.h 头注释。
// 字体复用固件已链接的 font_uni16_global（体积零增长，与 listdemo 同款）。
#include "ui/apps/pics_page.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {

namespace {
constexpr const char* kTag = "pics";
}

void PicsPage::BindRhythm() {
    // DeleteRhythm 回调 = 本页数据/视觉动作（组件纯逻辑，见 framework/delete_rhythm.h）
    rhythm_.on_enter_pending = [this] { RefreshList(); };
    rhythm_.on_cancel = [this] { RefreshList(); };
    rhythm_.on_confirm = [this] { DeleteSelected(); };
    rhythm_.can_enter = [this] { return view_ == View::kList && !items_.empty(); };
}

void PicsPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // ---------- 列表视图 ----------
    list_root_ = lv_obj_create(root_);
    lv_obj_set_size(list_root_, 400, 300);
    lv_obj_set_pos(list_root_, 0, 0);
    lv_obj_set_style_bg_opa(list_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_root_, 0, 0);
    lv_obj_set_style_pad_all(list_root_, 0, 0);
    lv_obj_remove_flag(list_root_, LV_OBJ_FLAG_SCROLLABLE);

    // 工单 46：标题"图片浏览"迁到 PageChrome 状态栏中区，顶带让位反色状态栏。
    // 固定 7 行槽位（滚动窗口由 PicListWindowStart 计算）：行高 26、间距 2
    for (int i = 0; i < kListRows; ++i) {
        lv_obj_t* label = lv_label_create(list_root_);
        lv_obj_set_style_text_font(label, &font_uni16_global, 0);
        lv_obj_set_size(label, 340, 26);
        lv_obj_set_pos(label, 30, 34 + 28 * i);
        lv_obj_set_style_pad_hor(label, 6, 0);
        lv_obj_set_style_pad_ver(label, 3, 0);
        lv_obj_set_style_radius(label, 4, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_label_set_text(label, "");
        row_labels_[i] = label;
    }

    list_status_label_ = lv_label_create(list_root_);
    lv_obj_set_style_text_font(list_status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(list_status_label_, lv_color_white(), 0);
    lv_obj_set_size(list_status_label_, 380, 18);
    lv_obj_set_pos(list_status_label_, 10, 234);
    lv_label_set_long_mode(list_status_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(list_status_label_, " ");

    // ---------- 查看视图 ----------
    viewer_root_ = lv_obj_create(root_);
    lv_obj_set_size(viewer_root_, 400, 300);
    lv_obj_set_pos(viewer_root_, 0, 0);
    lv_obj_set_style_bg_opa(viewer_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(viewer_root_, 0, 0);
    lv_obj_set_style_pad_all(viewer_root_, 0, 0);
    lv_obj_remove_flag(viewer_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(viewer_root_, LV_OBJ_FLAG_HIDDEN);

    // canvas 缓冲：RGB565，stride 按当前 LVGL 对齐配置运行时计算
    //（400×244×2 ≈ 191KB；真机大块自动落 PSRAM——SPIRAM_MALLOC_ALWAYSINTERNAL）
    canvas_stride_ = static_cast<int>(
        lv_draw_buf_width_to_stride(kCanvasW, LV_COLOR_FORMAT_RGB565));
    canvas_buf_.assign(static_cast<size_t>(canvas_stride_) * kCanvasH, 0);

    canvas_ = lv_canvas_create(viewer_root_);
    lv_canvas_set_buffer(canvas_, canvas_buf_.data(), kCanvasW, kCanvasH,
                         LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(canvas_, 0, kCanvasY);  // 工单 46：下移让位反色状态栏（画布尺寸不变）

    viewer_error_label_ = lv_label_create(viewer_root_);
    lv_obj_set_style_text_font(viewer_error_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(viewer_error_label_, lv_color_white(), 0);
    lv_obj_set_size(viewer_error_label_, 360, 64);
    lv_obj_set_pos(viewer_error_label_, 20, 110);  // 工单 46：随画布下移居中（24..268）
    lv_label_set_long_mode(viewer_error_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(viewer_error_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(viewer_error_label_, "");
    lv_obj_add_flag(viewer_error_label_, LV_OBJ_FLAG_HIDDEN);

    viewer_info_ = lv_label_create(viewer_root_);
    lv_obj_set_style_text_font(viewer_info_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(viewer_info_, lv_color_white(), 0);
    lv_obj_set_size(viewer_info_, 250, 16);
    lv_obj_set_pos(viewer_info_, 8, 270);  // 工单 46：画布下移后随之下移（画布底 268）
    lv_label_set_long_mode(viewer_info_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(viewer_info_, " ");

    viewer_mode_ = lv_label_create(viewer_root_);
    lv_obj_set_style_text_font(viewer_mode_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(viewer_mode_, lv_color_white(), 0);
    lv_obj_set_size(viewer_mode_, 140, 16);
    lv_obj_set_pos(viewer_mode_, 254, 270);
    lv_label_set_long_mode(viewer_mode_, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(viewer_mode_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(viewer_mode_, " ");

    // 工单 46：查看视图键位提示由 PageChrome 承载（见 ShowView 切换文案）。

    // 闪烁定时器：半周期 250ms（与 DeleteRhythm::BlinkVisible 相位同源，
    // 同 listdemo 模式：回调在 lv_timer_handler 内执行，页面不自锁）。
    blink_timer_.Create(&PicsPage::BlinkTimerCb, DeleteRhythm::kBlinkHalfPeriodMs,
                        this);  // 建后即暂停（PageTickTimer，工单 34）

    // 逻辑状态（items_/selected_/view_/偏好）不在 Build 初始化——
    // Build 可重入（工单 23），初始化在构造函数/成员默认值。

    // 工单 46：反色状态栏（中区=标题）+ 5×7 提示行（最后构建盖在两视图之上）
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.SetCenterText("图片浏览");
    chrome_.Build(root_, kPageId, kSemList);
}

void PicsPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    blink_timer_.OnEnter();
    RescanList();  // SD 内容可能在离开期间变化，每次进入重扫
    if (view_ == View::kViewer) {
        // 查看态跨中断（对话页拉起/常驻预算驱逐）保持：重新解码渲染
        ShowView(View::kViewer);
        LoadAndRender();
    } else {
        ShowView(View::kList);
        RefreshList();
    }
}

void PicsPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    blink_timer_.OnLeave();
    rhythm_.Reset();  // 离开页面静默退出待删态（不触发回调画已隐藏控件）
}

bool PicsPage::Destroy() {
    blink_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);  // 级联销毁 list_root_/viewer_root_/canvas 等整棵树
        root_ = nullptr;
    }
    chrome_.Destroy();
    for (lv_obj_t*& row : row_labels_) {
        row = nullptr;
    }
    list_status_label_ = nullptr;
    list_root_ = nullptr;
    viewer_root_ = nullptr;
    canvas_ = nullptr;
    viewer_info_ = nullptr;
    viewer_mode_ = nullptr;
    viewer_error_label_ = nullptr;
    // 渲染缓存释放（工单 23：PSRAM 大块归还；逻辑状态保持）
    std::vector<uint8_t>().swap(canvas_buf_);
    canvas_stride_ = 0;
    std::vector<uint8_t>().swap(gray_);
    std::vector<int32_t>().swap(fs_scratch_);
    cached_.Clear();
    cached_name_.clear();
    cached_valid_ = false;
    return true;
}

bool PicsPage::OnKey(const KeyEvent& key) {
    const uint32_t now = NowMs();

    if (view_ == View::kViewer) {
        // ---- 查看视图 ----
        if (key.action == KeyAction::kShortPress) {
            if (items_.empty()) {
                ExitViewer();  // 防御：图已删空 → 回列表
                return true;
            }
            const int n = static_cast<int>(items_.size());
            if (key.key == Key::kBoot) {
                selected_ = (selected_ + 1) % n;  // 下一张
                LoadAndRender();
                return true;
            }
            if (key.key == Key::kUser) {
                selected_ = (selected_ + n - 1) % n;  // 上一张
                LoadAndRender();
                return true;
            }
            return false;
        }
        if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
            // KEY 长按 = cover/contain 切换（缓存命中 → 零重解码，秒切）
            fit_ = (fit_ == PicFit::kContain) ? PicFit::kCover : PicFit::kContain;
            if (cached_valid_) {
                RenderPipeline();
                UpdateViewerInfo();
            }
            return true;
        }
        if (key.action == KeyAction::kLongPress && key.key == Key::kBoot) {
            ExitViewer();  // BOOT 长按 = 回列表（本页消费，覆盖全局兜底）
            return true;
        }
        if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser) {
            // KEY 双击 = 抖动模式循环（全局预留键 → 页面自有语义）
            switch (dither_pref_) {
                case PicDither::kAuto: dither_pref_ = PicDither::kFloyd; break;
                case PicDither::kFloyd: dither_pref_ = PicDither::kBayer; break;
                case PicDither::kBayer:
                default: dither_pref_ = PicDither::kAuto; break;
            }
            if (cached_valid_) {
                RenderPipeline();
                UpdateViewerInfo();
            }
            return true;
        }
        // BOOT 双击不消费 → 全局兜底 AI 对话
        return false;
    }

    // ---- 列表视图 ----
    // 删除节奏优先：KEY 长按进待删/确认、待删态 BOOT 短按取消都被节奏消费
    if (rhythm_.OnKey(key, now)) {
        return true;
    }
    if (key.action == KeyAction::kShortPress && !items_.empty()) {
        const int n = static_cast<int>(items_.size());
        if (key.key == Key::kBoot) {
            selected_ = (selected_ + 1) % n;  // 下一项
            RefreshList();
            return true;
        }
        if (key.key == Key::kUser) {
            selected_ = (selected_ + n - 1) % n;  // 上一项
            RefreshList();
            return true;
        }
        return false;
    }
    if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser && !items_.empty()) {
        OpenViewer();  // KEY 双击 = 查看选中图片
        return true;
    }
    // BOOT 长按（回主菜单）/ BOOT 双击（AI 对话）/ KEY 双击空列表 /
    // KEY 长按空列表（被 can_enter 闸门拒绝）：不消费 → 全局兜底或静默丢弃
    return false;
}

void PicsPage::OnRedraw() {
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（两视图共用，时间/WiFi/电量）
    if (view_ == View::kList) {
        rhythm_.Tick(NowMs());  // 4s 超时兜底（闪烁定时器在待删态更快 Tick）
    }
    // 查看视图为静态画面，无周期内容（避免无谓整屏重刷）
}

void PicsPage::ShowView(View v) {
    view_ = v;
    if (list_root_ == nullptr || viewer_root_ == nullptr) {
        return;
    }
    if (v == View::kList) {
        lv_obj_add_flag(viewer_root_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(list_root_, LV_OBJ_FLAG_HIDDEN);
        chrome_.SetKeySemantics(kPageId, kSemList);  // 工单 46/54：提示行+牌随视图切换
    } else {
        lv_obj_add_flag(list_root_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(viewer_root_, LV_OBJ_FLAG_HIDDEN);
        chrome_.SetKeySemantics(kPageId, kSemViewer);
    }
}

void PicsPage::RescanList() {
    items_.clear();
    list_status_.clear();
    if (ctx_.pics == nullptr) {
        list_status_ = "服务未就绪";
    } else if (!ctx_.pics->Ready()) {
        list_status_ = ctx_.pics->StatusMessage();  // "未检测到 SD 卡" 等
        if (list_status_.empty()) list_status_ = "存储不可用";
    } else {
        for (const PicFileInfo& f : ctx_.pics->List()) {
            items_.push_back(f.name);
        }
        list_status_ = ctx_.pics->StatusMessage();  // 目录缺图文案（正常 = 空串）
    }
    // 选中位钳位（外部删除/换卡后仍安全）
    if (selected_ >= static_cast<int>(items_.size())) {
        selected_ = items_.empty() ? 0 : static_cast<int>(items_.size()) - 1;
    }
    // 查看态引用的文件已消失 → 退出查看回列表（避免对着已删文件解码报错）
    if (view_ == View::kViewer && items_.empty()) {
        view_ = View::kList;
        cached_.Clear();
        cached_valid_ = false;
        cached_name_.clear();
    }
}

void PicsPage::RefreshList() {
    if (list_root_ == nullptr) {
        return;
    }
    const uint32_t now = NowMs();

    // 工单 46：状态栏中区 = 标题 + 张数
    char buf[96];
    std::snprintf(buf, sizeof(buf), "图片浏览 · %u 张", static_cast<unsigned>(items_.size()));
    chrome_.SetCenterText(buf);

    const int start = PicListWindowStart(static_cast<int>(items_.size()), selected_, kListRows);
    const bool blink_on = rhythm_.BlinkVisible(now);
    for (int i = 0; i < kListRows; ++i) {
        lv_obj_t* label = row_labels_[i];
        if (label == nullptr) {
            continue;
        }
        const int idx = start + i;
        if (idx >= static_cast<int>(items_.size())) {
            SetLabelIfChanged(label, "");
            lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
            continue;
        }
        const bool sel = (idx == selected_);
        std::snprintf(buf, sizeof(buf), "%s %s", sel ? ">" : " ", items_[idx].c_str());
        SetLabelIfChanged(label, buf);
        // 选中行反白；待删态随闪烁相位在"反白/正常"间交替（1-bit 屏上即行闪烁）
        const bool invert = sel && (!rhythm_.pending() || blink_on);
        lv_obj_set_style_bg_opa(label, invert ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(label, lv_color_white(), 0);
        lv_obj_set_style_text_color(label, invert ? lv_color_black() : lv_color_white(), 0);
    }

    // 工单 43 R2：待删提示改由底部提示行承载（行内状态行不再重复节奏文案）
    if (!status_override_.empty()) {
        SetLabelIfChanged(list_status_label_, status_override_.c_str());
        status_override_.clear();  // 一次性提示，显示后清空
    } else if (!list_status_.empty()) {
        SetLabelIfChanged(list_status_label_, list_status_.c_str());
    } else {
        SetLabelIfChanged(list_status_label_, " ");
    }
    // 底部提示行：待删态切换节奏文案（250ms 轮询内自动回切）
    chrome_.SetKeySemantics(kPageId,
                            rhythm_.pending() ? DeleteRhythm::kPendingSem : kSemList);
}

void PicsPage::DeleteSelected() {
    if (selected_ < 0 || selected_ >= static_cast<int>(items_.size())) {
        return;
    }
    const std::string name = items_[selected_];
    bool ok = ctx_.pics != nullptr && ctx_.pics->Remove(name);
    UiLogf(ctx_.log, ok ? LogLevel::kInfo : LogLevel::kWarn, kTag,
           "删除 %s：%s", name.c_str(), ok ? "成功" : "失败");
    if (!ok) {
        status_override_ = "删除失败：" + name;
    }
    RescanList();   // 重扫（selected_ 自动钳位）
    RefreshList();
}

void PicsPage::OpenViewer() {
    if (items_.empty()) {
        return;
    }
    ShowView(View::kViewer);
    LoadAndRender();
}

void PicsPage::ExitViewer() {
    ShowView(View::kList);
    RescanList();
    RefreshList();
}

void PicsPage::LoadAndRender() {
    if (selected_ < 0 || selected_ >= static_cast<int>(items_.size())) {
        SetViewerError("无图片");
        UpdateViewerInfo();
        return;
    }
    const std::string name = items_[selected_];
    viewer_error_.clear();

    // 解码前视觉反馈：先刷"正在载入"一帧（解码同步阻塞 UI 线程数百 ms，
    // 反射屏全刷慢——无反馈会被误判死机；按键经投递队列排队，恢复后仍生效）
    char buf[96];
    std::snprintf(buf, sizeof(buf), "正在载入 %s…", name.c_str());
    SetLabelIfChanged(viewer_info_, buf);
    SetLabelIfChanged(viewer_mode_, " ");
    lv_obj_invalidate(root_);
    lv_refr_now(lv_display_get_default());

    const uint32_t t0 = NowMs();
    if (!cached_valid_ || cached_name_ != name) {
        cached_.Clear();
        cached_valid_ = false;
        cached_name_.clear();
        std::string err;
        PicDecodeHint hint{kCanvasW, kCanvasH};
        if (ctx_.pics == nullptr) {
            SetViewerError("服务未就绪");
            UpdateViewerInfo();
            return;
        }
        if (!ctx_.pics->Decode(name, hint, &cached_, &err)) {
            last_decode_ms_ = NowMs() - t0;
            UiLogf(ctx_.log, LogLevel::kWarn, kTag, "解码失败 %s：%s（%ums）",
                   name.c_str(), err.c_str(), static_cast<unsigned>(last_decode_ms_));
            SetViewerError(err.empty() ? "解码失败" : err);
            UpdateViewerInfo();
            return;
        }
        cached_valid_ = true;
        cached_name_ = name;
        last_decode_ms_ = NowMs() - t0;
        UiLogf(ctx_.log, LogLevel::kInfo, kTag,
               "解码 %s：原图 %dx%d → 输出 %dx%d，%ums", name.c_str(),
               cached_.orig_width, cached_.orig_height, cached_.width, cached_.height,
               static_cast<unsigned>(last_decode_ms_));
    } else {
        last_decode_ms_ = 0;  // 缓存命中（cover/contain、抖动切换零重解码）
    }

    const uint32_t t1 = NowMs();
    RenderPipeline();
    last_render_ms_ = NowMs() - t1;
    UiLogf(ctx_.log, LogLevel::kInfo, kTag, "渲染 %s：%dx%d %s·%s，%ums",
           name.c_str(), cached_.width, cached_.height, PicFitLabel(fit_),
           PicDitherModeLabel(dither_effective_), static_cast<unsigned>(last_render_ms_));
    UpdateViewerInfo();
}

void PicsPage::RenderPipeline() {
    if (!cached_valid_ || canvas_ == nullptr) {
        return;
    }
    const PicGeometry g = PicComputeGeometry(cached_.width, cached_.height,
                                             kCanvasW, kCanvasH, fit_);
    if (g.dst_w <= 0 || g.dst_h <= 0) {
        SetViewerError("图像尺寸异常");
        return;
    }
    gray_.assign(static_cast<size_t>(g.dst_w) * g.dst_h, 0);
    PicToGrayScaled(cached_.Rgb888(), cached_.width, cached_.height, g, gray_.data());

    // 抖动策略：auto = 照片（中间调连续）→ Floyd-Steinberg；
    // 图形（线稿/文字，双峰）→ Bayer（无边缘蠕虫伪影，逐像素独立更稳定）
    const PicClass cls = PicClassify(gray_.data(), g.dst_w, g.dst_h);
    dither_effective_ = PicResolveDither(dither_pref_, cls);
    if (dither_effective_ == PicDither::kFloyd) {
        fs_scratch_.assign(static_cast<size_t>(g.dst_w) * 2, 0);
        PicDitherFloyd(gray_.data(), g.dst_w, g.dst_h, gray_.data(), fs_scratch_.data());
    } else {
        PicDitherBayer(gray_.data(), g.dst_w, g.dst_h, gray_.data());
    }
    WriteCanvas(g);
    viewer_error_.clear();
    if (viewer_error_label_ != nullptr) {
        lv_obj_add_flag(viewer_error_label_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PicsPage::WriteCanvas(const PicGeometry& g) {
    if (canvas_ == nullptr || canvas_buf_.empty()) {
        return;
    }
    FillCanvasBlack();  // contain 留边 / 全画布底色 = 黑
    for (int dy = 0; dy < g.dst_h; ++dy) {
        uint16_t* row = reinterpret_cast<uint16_t*>(
            canvas_buf_.data() + static_cast<size_t>(g.dst_y + dy) * canvas_stride_);
        const uint8_t* bits = gray_.data() + static_cast<size_t>(dy) * g.dst_w;
        for (int dx = 0; dx < g.dst_w; ++dx) {
            // 纯黑白像素（阈值管线：<0x7FFF → 黑）；抖动灰阶已由模型量化
            row[g.dst_x + dx] = (bits[dx] >= 128) ? 0xFFFF : 0x0000;
        }
    }
    lv_obj_invalidate(canvas_);
}

void PicsPage::FillCanvasBlack() {
    if (canvas_buf_.empty()) {
        return;
    }
    std::fill(canvas_buf_.begin(), canvas_buf_.end(), static_cast<uint8_t>(0));
}

void PicsPage::SetViewerError(const std::string& message) {
    viewer_error_ = message;
    FillCanvasBlack();
    if (canvas_ != nullptr) {
        lv_obj_invalidate(canvas_);
    }
    if (viewer_error_label_ != nullptr) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "无法显示\n%s", message.c_str());
        lv_label_set_text(viewer_error_label_, buf);
        lv_obj_remove_flag(viewer_error_label_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PicsPage::UpdateViewerInfo() {
    char buf[96];
    if (!viewer_error_.empty()) {
        std::snprintf(buf, sizeof(buf), "<%d/%u> [错误]",
                      selected_ + 1, static_cast<unsigned>(items_.size()));
        SetLabelIfChanged(viewer_info_, buf);
        const std::string name = (selected_ >= 0 && selected_ < static_cast<int>(items_.size()))
                                     ? items_[selected_] : std::string();
        SetLabelIfChanged(viewer_mode_, name.c_str());
        return;
    }
    std::snprintf(buf, sizeof(buf), "<%d/%u> %s", selected_ + 1,
                  static_cast<unsigned>(items_.size()), cached_name_.c_str());
    SetLabelIfChanged(viewer_info_, buf);
    if (dither_pref_ == PicDither::kAuto) {
        std::snprintf(buf, sizeof(buf), "%s·自动(%s)", PicFitLabel(fit_),
                      PicDitherModeLabel(dither_effective_));
    } else {
        std::snprintf(buf, sizeof(buf), "%s·%s", PicFitLabel(fit_),
                      PicDitherModeLabel(dither_pref_));
    }
    SetLabelIfChanged(viewer_mode_, buf);
}

void PicsPage::SetLabelIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr) {
        return;
    }
    // "文本变化才写"（README §2.9 模式）：避免 1Hz 重绘无谓失效脏区
    if (std::strcmp(lv_label_get_text(label), text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
}

uint32_t PicsPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

void PicsPage::BlinkTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PicsPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr || !self->rhythm_.pending()) {
        return;  // 非待删态零操作
    }
    self->rhythm_.Tick(self->NowMs());  // 超时判定比 1Hz OnRedraw 更精确
    self->RefreshList();                // 闪烁相位翻转
}

}  // namespace rlcd_ui
