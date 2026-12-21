// 音乐 App 页面（工单 15）。布局/键位/视图仲裁契约见 music_page.h 头注释；
// 状态机与文案/格式化全部在 music_model.cc（宿主断言见 ui/tests/test_framework.cc
// "工单 15" 节，渲染快照断言见 sim/tests/test_sim_render.cc）。
//
// 字体复用固件已链接的字体（体积零增长）：
// - font_uni16_global：GB2312 一级∪UI 补字（工单 47 全局资产）
// - alibaba_puhui_48：本地播放视图的已播时长数字（hello/weather 页同款）
#include "ui/apps/music_page.h"

#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(alibaba_puhui_48);
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

constexpr int kScrW = 400;
constexpr int kScrH = 300;
constexpr int kPad = 12;

constexpr int kRowY0 = 34;    // 列表首行 y
constexpr int kRowH = 26;     // 行高
constexpr int kRowGap = 2;    // 行距
constexpr int kRowW = 376;    // 行宽（x=kPad）

lv_obj_t* MakeLabel(lv_obj_t* parent, const lv_font_t* font, lv_color_t color,
                    const char* text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t* MakeCenterLine(lv_obj_t* parent, int y, const char* text) {
    lv_obj_t* label = MakeLabel(parent, &font_uni16_global, lv_color_white(), text);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, kScrW);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

// 进度条（番茄钟页同款样式：白轨黑填充 + 内缩 2px 形成白边）
lv_obj_t* MakeProgressBar(lv_obj_t* parent, int x, int y, int w) {
    lv_obj_t* bar = lv_bar_create(parent);
    lv_obj_set_size(bar, w, 12);
    lv_obj_set_pos(bar, x, y);
    lv_bar_set_range(bar, 0, 1000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, lv_color_white(), 0);
    lv_obj_set_style_radius(bar, 6, 0);
    lv_obj_set_style_pad_all(bar, 2, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 4, LV_PART_INDICATOR);
    return bar;
}

// 全屏子视图容器（三视图互斥显隐）
lv_obj_t* MakeView(lv_obj_t* parent) {
    lv_obj_t* view = lv_obj_create(parent);
    lv_obj_set_size(view, kScrW, kScrH);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_set_style_bg_opa(view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(view, 0, 0);
    lv_obj_set_style_pad_all(view, 0, 0);
    lv_obj_set_style_radius(view, 0, 0);
    lv_obj_remove_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    return view;
}

}  // namespace

MusicPage::MusicPage(const AppContext& ctx, MusicSource* local, MusicFeed* stream)
    : ctx_(ctx), local_(local), stream_(stream), chrome_(ctx) {
    BindRhythm();
}

void MusicPage::BindRhythm() {
    // DeleteRhythm 回调 = 本页数据/视觉动作（组件纯逻辑，见 framework/delete_rhythm.h）
    rhythm_.on_enter_pending = [this] { RefreshList(); };
    rhythm_.on_cancel = [this] { RefreshList(); };
    rhythm_.on_confirm = [this] { DeleteSelected(); };
    rhythm_.can_enter = [this] { return !tracks_.empty(); };
}

void MusicPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏黑底、不可滚动；初始 HIDDEN（可见性约定见 page.h）
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, kScrW, kScrH);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // ===== ① 列表视图 =====
    // 工单 46：顶带（标题/墙钟/电量）由 PageChrome 反色状态栏取代——标题迁到状态栏
    // 中区（SetCenterMode kCustom），时间/电量/WiFi 由 chrome 统一呈现。
    list_view_ = MakeView(root_);
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = lv_label_create(list_view_);
        lv_obj_set_style_text_font(label, &font_uni16_global, 0);
        lv_obj_set_size(label, kRowW, kRowH);
        lv_obj_set_pos(label, kPad, kRowY0 + (kRowH + kRowGap) * i);
        lv_obj_set_style_pad_hor(label, 6, 0);
        lv_obj_set_style_pad_ver(label, 3, 0);
        lv_obj_set_style_radius(label, 4, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_label_set_text(label, "");
        row_labels_[i] = label;
    }
    // 空态引导（三行居中，仅空列表时显示）
    empty_labels_[0] = MakeCenterLine(list_view_, 84, "");
    empty_labels_[1] = MakeCenterLine(list_view_, 124, "");
    empty_labels_[2] = MakeCenterLine(list_view_, 156, "");
    list_status_label_ = MakeCenterLine(list_view_, 212, "");

    // ===== ② 本地播放视图 =====
    local_view_ = MakeView(root_);
    local_name_label_ = MakeLabel(local_view_, &font_uni16_global, lv_color_white(), "");
    lv_obj_set_size(local_name_label_, kRowW, 24);
    lv_obj_set_pos(local_name_label_, kPad, 44);
    lv_label_set_long_mode(local_name_label_, LV_LABEL_LONG_DOT);
    local_pos_label_ = MakeLabel(local_view_, &alibaba_puhui_48, lv_color_white(), "00:00");
    lv_obj_align(local_pos_label_, LV_ALIGN_TOP_LEFT, 56, 76);
    local_dur_label_ = MakeLabel(local_view_, &font_uni16_global, lv_color_white(), "/ --:--");
    lv_obj_align(local_dur_label_, LV_ALIGN_TOP_LEFT, 244, 104);
    local_bar_ = MakeProgressBar(local_view_, 32, 146, 336);
    local_state_label_ = MakeCenterLine(local_view_, 170, "");

    // ===== ③ 推流歌词视图 =====
    stream_view_ = MakeView(root_);
    stream_title_label_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_white(), "");
    lv_obj_set_size(stream_title_label_, kRowW, 22);
    lv_obj_set_pos(stream_title_label_, kPad, 36);
    lv_label_set_long_mode(stream_title_label_, LV_LABEL_LONG_DOT);
    stream_artist_label_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_white(), "");
    lv_obj_set_size(stream_artist_label_, kRowW, 22);
    lv_obj_set_pos(stream_artist_label_, kPad, 60);
    lv_label_set_long_mode(stream_artist_label_, LV_LABEL_LONG_DOT);
    lv_obj_t* sep = lv_obj_create(stream_view_);
    lv_obj_set_size(sep, kRowW, 1);
    lv_obj_set_pos(sep, kPad, 88);
    lv_obj_set_style_bg_color(sep, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_set_style_radius(sep, 0, 0);
    lv_obj_remove_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
    stream_lyric_prev_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_white(), "");
    lv_obj_set_size(stream_lyric_prev_, kRowW, 24);
    lv_obj_set_pos(stream_lyric_prev_, kPad, 96);
    lv_label_set_long_mode(stream_lyric_prev_, LV_LABEL_LONG_DOT);
    // 当前句反白条（1-bit 屏"醒目"语义 = 白底黑字，与选中行/今天格同款）
    stream_lyric_cur_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_black(), "");
    lv_obj_set_size(stream_lyric_cur_, kScrW, 30);
    lv_obj_set_pos(stream_lyric_cur_, 0, 122);
    lv_obj_set_style_bg_color(stream_lyric_cur_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(stream_lyric_cur_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(stream_lyric_cur_, kPad, 0);
    lv_obj_set_style_pad_ver(stream_lyric_cur_, 5, 0);
    lv_obj_set_style_radius(stream_lyric_cur_, 0, 0);
    lv_label_set_long_mode(stream_lyric_cur_, LV_LABEL_LONG_DOT);
    stream_lyric_next_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_white(), "");
    lv_obj_set_size(stream_lyric_next_, kRowW, 24);
    lv_obj_set_pos(stream_lyric_next_, kPad, 156);
    lv_label_set_long_mode(stream_lyric_next_, LV_LABEL_LONG_DOT);
    stream_bar_ = MakeProgressBar(stream_view_, kPad, 192, 250);
    stream_time_label_ = MakeLabel(stream_view_, &font_uni16_global, lv_color_white(), "00:00");
    lv_obj_set_pos(stream_time_label_, 276, 190);
    stream_status_label_ = MakeCenterLine(stream_view_, 244, "AI 推流播放中");

    // 页内刷新定时器（listdemo 闪烁 / pomodoro tick 同款模式）：250ms =
    // DeleteRhythm 闪烁半周期，同相位驱动行闪烁 + 快照轮询 + 视图仲裁。
    tick_timer_.Create(&MusicPage::TickTimerCb, kTickPeriodMs, this);  // 建后即暂停

    // 工单 46：反色状态栏（中区 = 视图标题）+ 5×7 提示行（随视图切换文案）。
    // 最后构建：状态栏/提示行盖在三视图之上（视图为全屏透明容器，内容均在 y34+）。
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.Build(root_, kPageId, kSemList);
}

void MusicPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 列表重扫 + SD 就绪缓存（含文件 IO，仅进页/删除后低频调用——契约见 music_model.h）
    sd_ready_ = (local_ != nullptr) && local_->SdReady();
    if (local_ != nullptr) {
        tracks_ = local_->ListTracks();
        LoadSettings();  // NVS 模式 → 运行时引擎（页面是模式的持久化写者）
    }
    window_start_ = 0;
    rhythm_.Reset();

    // 视图仲裁（初始）：推流进行中 → 歌词视图；本地播放/暂停 → 播放视图；否则列表
    last_stream_active_ = false;
    if (stream_ != nullptr) {
        last_stream_active_ = stream_->GetStream().active;
    }
    if (last_stream_active_) {
        view_ = View::kStream;
    } else {
        if (local_ != nullptr) {
            last_local_ = local_->GetSnapshot();
        }
        view_ = PickLocalView();
    }

    tick_timer_.OnEnter();
    Refresh();
}

void MusicPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    tick_timer_.OnLeave();
    rhythm_.Reset();  // 离开页面静默退出待删态（不触发回调画已隐藏控件）
}

// 工单 23 常驻内存预算：销毁对象树 + tick 定时器（Build 可重入：重建会再建）。
// 播放业务态在 MusicSource（真机 MusicPlayer 任务），不受视图销毁影响——
// 离开页面音乐继续播（后台出声），重进页面按仲裁规则回到对应视图。
bool MusicPage::Destroy() {
    tick_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);  // 级联销毁三视图整棵树
        root_ = nullptr;
    }
    list_view_ = nullptr;
    for (lv_obj_t*& row : row_labels_) {
        row = nullptr;
    }
    list_status_label_ = nullptr;
    for (lv_obj_t*& label : empty_labels_) {
        label = nullptr;
    }
    local_view_ = nullptr;
    local_name_label_ = nullptr;
    local_pos_label_ = nullptr;
    local_dur_label_ = nullptr;
    local_bar_ = nullptr;
    local_state_label_ = nullptr;
    stream_view_ = nullptr;
    stream_title_label_ = nullptr;
    stream_artist_label_ = nullptr;
    stream_lyric_prev_ = nullptr;
    stream_lyric_cur_ = nullptr;
    stream_lyric_next_ = nullptr;
    stream_bar_ = nullptr;
    stream_time_label_ = nullptr;
    stream_status_label_ = nullptr;
    chrome_.Destroy();
    return true;
}

bool MusicPage::OnKey(const KeyEvent& key) {
    const uint32_t now = NowMs();

    // ===== ③ 推流歌词视图：只消费 KEY 长按（切本地列表，推流继续） =====
    if (view_ == View::kStream) {
        if (key.key == Key::kUser && key.action == KeyAction::kLongPress) {
            view_ = View::kList;
            Refresh();
            return true;
        }
        // 其余不消费：BOOT 长按=回主菜单 / BOOT 双击=ToggleChat（application
        // 既有语义：对话触发 StopMusicPlayback 停推流）走全局兜底。
        return false;
    }

    // ===== ① 列表视图：删除节奏优先，其次导航/播放 =====
    if (view_ == View::kList) {
        if (rhythm_.OnKey(key, now)) {
            return true;  // 进待删/确认删除/BOOT 短按取消都被节奏消费
        }
        // 走到这里：节奏未消费（若刚被其它语义键取消，on_cancel 已刷新画面）。
        if (key.action == KeyAction::kShortPress && !tracks_.empty()) {
            if (key.key == Key::kBoot && local_ != nullptr) {
                local_->MoveSelection(1);   // 下一项（环绕）
                SyncLocal();
                RefreshList();
                return true;
            }
            if (key.key == Key::kUser && local_ != nullptr) {
                local_->MoveSelection(-1);  // 上一项（环绕）
                SyncLocal();
                RefreshList();
                return true;
            }
            return false;
        }
        if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser &&
            !tracks_.empty() && local_ != nullptr) {
            // KEY 双击 = 播放选中曲（spec 全局键位 KEY 双击预留 → 本页绑定；
            // 与删除节奏不冲突：待删态收到双击 = 取消待删并放行，框架语义）
            local_->PlayAt(static_cast<size_t>(selected()));
            SyncLocal();
            view_ = View::kLocal;
            Refresh();
            return true;
        }
        // KEY 长按（列表空时被节奏闸门拒绝）/ BOOT 长按 / BOOT 双击 / 原始事件：
        // 不消费 → 路由全局兜底或静默丢弃。
        return false;
    }

    // ===== ② 本地播放视图 =====
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot && local_ != nullptr) {
            local_->TogglePause();  // 暂停/恢复
            SyncLocal();
            RefreshLocal();
            return true;
        }
        if (key.key == Key::kUser && local_ != nullptr) {
            local_->Next();  // 下一曲（回绕）
            SyncLocal();
            RefreshLocal();
            return true;
        }
        return false;
    }
    if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser) {
        // KEY 双击 = 播放模式循环（once→next→loop），NVS 持久化
        const MusicPlayMode next = MusicModel::NextMode(last_local_.mode);
        if (local_ != nullptr) {
            local_->SetMode(next);
        }
        SyncLocal();
        SaveSettings();
        RefreshLocal();
        return true;
    }
    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        view_ = View::kList;  // 回列表（播放继续，后台出声）
        Refresh();
        return true;
    }
    // BOOT 长按 / BOOT 双击 / 原始事件：不消费 → 全局兜底。
    return false;
}

void MusicPage::OnRedraw() {
    const uint32_t now = NowMs();
    rhythm_.Tick(now);  // 4s 超时兜底（250ms tick 定时器为主，这里保底）
    Refresh();
}

void MusicPage::DeleteSelected() {
    if (local_ == nullptr || tracks_.empty()) {
        return;
    }
    local_->DeleteAt(static_cast<size_t>(selected()));
    // 删除后重扫同步（文件名列表与引擎一致；串口/外部删文件同样被拉齐）
    tracks_ = local_->ListTracks();
    sd_ready_ = local_->SdReady();
    last_local_ = local_->GetSnapshot();
    // 删的是正在播放曲目 → 引擎已停止：播放视图回列表
    if (view_ == View::kLocal && last_local_.state == LocalMusicState::kStopped) {
        view_ = View::kList;
    }
    Refresh();
}

void MusicPage::LoadSettings() {
    if (ctx_.settings == nullptr || local_ == nullptr) {
        return;
    }
    MusicPlayMode mode = MusicModel::kDefaultMode;
    MusicModel::ParseModeKey(
        ctx_.settings->GetString(MusicModel::kSettingsNs, MusicModel::kModeKey,
                                 MusicModel::ModeKey(MusicModel::kDefaultMode)),
        &mode);
    local_->SetMode(mode);
}

void MusicPage::SaveSettings() {
    if (ctx_.settings == nullptr) {
        return;
    }
    ctx_.settings->SetString(MusicModel::kSettingsNs, MusicModel::kModeKey,
                             MusicModel::ModeKey(last_local_.mode));
}

void MusicPage::SyncLocal() {
    if (local_ != nullptr) {
        last_local_ = local_->GetSnapshot();
    }
}

MusicPage::View MusicPage::PickLocalView() const {
    return (last_local_.state == LocalMusicState::kStopped) ? View::kList : View::kLocal;
}

void MusicPage::ArbitrateViews() {
    // 快照轮询（250ms tick / 1Hz redraw 驱动；getter 永不阻塞，契约见 music_model.h）
    if (local_ != nullptr) {
        last_local_ = local_->GetSnapshot();
    }
    MusicStreamSnapshot stream;
    if (stream_ != nullptr) {
        stream = stream_->GetStream();
    }

    // 推流边沿检测（决策：仅 inactive→active 边沿自动切入歌词视图——
    // "放首歌"即来即显；用户手动切走后不被轮询强行拉回，边沿语义不回弹）
    if (stream.active && !last_stream_active_) {
        view_ = View::kStream;
    } else if (!stream.active && last_stream_active_ && view_ == View::kStream) {
        // 推流结束且仍停留在歌词视图 → 回落本地视图（自然结束时 application
        // 还会 SwitchToWeatherPage→GoBack 整页退出，这里兜住"用户留在页内"的路径）
        view_ = PickLocalView();
    }
    last_stream_active_ = stream.active;

    // 本地播放自然停止（once 曲终/删除当前曲）→ 播放视图回列表
    if (view_ == View::kLocal && last_local_.state == LocalMusicState::kStopped) {
        view_ = View::kList;
    }
}

void MusicPage::Refresh() {
    if (root_ == nullptr) {
        return;
    }
    ArbitrateViews();
    switch (view_) {
        case View::kList:
            RefreshList();  // 中区标题（含曲目数）在 RefreshList 内组装
            break;
        case View::kLocal:
            chrome_.SetCenterText("本地播放");
            chrome_.SetKeySemantics(kPageId, kSemLocal);
            RefreshLocal();
            break;
        case View::kStream:
            chrome_.SetCenterText("AI 推流");
            chrome_.SetKeySemantics(kPageId, kSemStream);
            RefreshStream();
            break;
    }
    SetViewVisible(view_);
    chrome_.Refresh();  // 工单 46：状态栏三区（时间/中区标题/WiFi+电量）刷新
}

void MusicPage::RefreshList() {
    if (list_view_ == nullptr) {
        return;
    }
    const uint32_t now = NowMs();
    const int count = static_cast<int>(tracks_.size());
    const int sel = last_local_.selected;

    // 工单 46：状态栏中区 = 视图标题（本地列表态带曲目数）+ 列表键位提示行
    char buf[128];
    std::snprintf(buf, sizeof(buf), "本地 %d 首", count);
    chrome_.SetCenterText(buf);
    chrome_.SetKeySemantics(kPageId, kSemList);

    // 滚动窗口（选中行保持可见，带滞后：出窗才移动）
    if (count <= kMaxRows) {
        window_start_ = 0;
    } else {
        if (sel < window_start_) {
            window_start_ = sel;
        } else if (sel >= window_start_ + kMaxRows) {
            window_start_ = sel - kMaxRows + 1;
        }
    }

    const bool blink_on = rhythm_.BlinkVisible(now);
    const bool empty = (count == 0);
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = row_labels_[i];
        if (label == nullptr) {
            continue;
        }
        const int idx = window_start_ + i;
        if (empty || idx >= count) {
            SetLabelIfChanged(label, "");
            lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
            continue;
        }
        const bool is_sel = (idx == sel);
        const bool is_playing = (idx == last_local_.track_index &&
                                 last_local_.state != LocalMusicState::kStopped);
        std::snprintf(buf, sizeof(buf), "%s%s %s", is_sel ? ">" : " ",
                      is_playing ? "♪" : " ",
                      MusicModel::DisplayName(tracks_[idx]).c_str());
        SetLabelIfChanged(label, buf);
        // 选中行反白；待删态随闪烁相位在"反白/正常"间交替（listdemo 同款视觉）
        const bool invert = is_sel && (!rhythm_.pending() || blink_on);
        lv_obj_set_style_bg_opa(label, invert ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(label, lv_color_white(), 0);
        lv_obj_set_style_text_color(label, invert ? lv_color_black() : lv_color_white(), 0);
    }

    // 空态引导三行（无卡降级：spec 用户故事 30 的"没有卡也不崩"呈现面）
    for (int i = 0; i < 3; ++i) {
        if (empty_labels_[i] == nullptr) {
            continue;
        }
        if (empty) {
            const char* text = (i == 0) ? MusicModel::EmptyTitle(sd_ready_)
                               : (i == 1) ? MusicModel::EmptyHintLine1(sd_ready_)
                                          : MusicModel::EmptyHintLine2();
            SetLabelIfChanged(empty_labels_[i], text);
        } else {
            SetLabelIfChanged(empty_labels_[i], "");
        }
    }

    // 状态行：模式/计数信息（工单 43 R2：待删提示改由底部提示行承载，
    // 行内状态行不再重复节奏文案——DeleteRhythm::kPendingHint 单一来源）
    if (empty) {
        status_text_ = "";
    } else {
        char mode_buf[64];
        std::snprintf(mode_buf, sizeof(mode_buf), "共 %d 首 · 模式:%s", count,
                      MusicModel::ModeText(last_local_.mode));
        status_text_ = mode_buf;
    }
    SetLabelIfChanged(list_status_label_, status_text_.empty() ? " " : status_text_.c_str());
    // 底部提示行：待删态切换节奏语义（250ms 轮询内自动回切，§2.5 节奏统一；
    // 工单 54 同源：待删态长按 KEY 文字牌 = "DELETE"）
    chrome_.SetKeySemantics(kPageId,
                            rhythm_.pending() ? DeleteRhythm::kPendingSem : kSemList);
}

void MusicPage::RefreshLocal() {
    if (local_view_ == nullptr) {
        return;
    }
    const LocalMusicSnapshot& snap = last_local_;
    SetLabelIfChanged(local_name_label_,
                      snap.track_path.empty() ? ""
                                              : MusicModel::DisplayName(snap.track_path).c_str());

    // 48px 已播 + 16px 总时长（未知显示 --:--；FormatPosition(pos,0)="MM:SS"）
    const std::string pos = MusicModel::FormatPosition(snap.position_ms, 0);
    SetLabelIfChanged(local_pos_label_, pos.c_str());
    const std::string dur = (snap.duration_ms > 1)
                                ? "/ " + MusicModel::FormatPosition(snap.duration_ms, 0)
                                : "/ --:--";
    SetLabelIfChanged(local_dur_label_, dur.c_str());

    const int permille = MusicModel::ProgressPermille(snap.position_ms, snap.duration_ms);
    if (lv_bar_get_value(local_bar_) != permille) {
        lv_bar_set_value(local_bar_, permille, LV_ANIM_OFF);
    }

    // 状态行：状态文案 + 模式 + 曲目序号（"播放中 · 模式:循环 · 2/6"）
    char buf[96];
    if (snap.track_count > 0 && snap.track_index >= 0) {
        std::snprintf(buf, sizeof(buf), "%s · 模式:%s · %d/%u",
                      MusicModel::StateText(snap), MusicModel::ModeText(snap.mode),
                      snap.track_index + 1, static_cast<unsigned>(snap.track_count));
    } else {
        std::snprintf(buf, sizeof(buf), "%s · 模式:%s", MusicModel::StateText(snap),
                      MusicModel::ModeText(snap.mode));
    }
    SetLabelIfChanged(local_state_label_, buf);
}

void MusicPage::RefreshStream() {
    if (stream_view_ == nullptr || stream_ == nullptr) {
        return;
    }
    const MusicStreamSnapshot s = stream_->GetStream();
    SetLabelIfChanged(stream_title_label_, s.title.empty() ? "未播放" : s.title.c_str());
    SetLabelIfChanged(stream_artist_label_, s.artist.empty() ? "未知歌手" : s.artist.c_str());

    std::string prev, cur, next;
    MusicModel::SplitLyric(s.lyric, &prev, &cur, &next);
    SetLabelIfChanged(stream_lyric_prev_, prev.empty() ? " " : prev.c_str());
    SetLabelIfChanged(stream_lyric_cur_, cur.empty() ? " " : cur.c_str());
    SetLabelIfChanged(stream_lyric_next_, next.empty() ? " " : next.c_str());

    const int permille = MusicModel::ProgressPermille(s.position_ms, s.duration_ms);
    if (lv_bar_get_value(stream_bar_) != permille) {
        lv_bar_set_value(stream_bar_, permille, LV_ANIM_OFF);
    }
    const std::string time_text = MusicModel::FormatPosition(s.position_ms, s.duration_ms);
    SetLabelIfChanged(stream_time_label_, time_text.c_str());
    SetLabelIfChanged(stream_status_label_,
                      s.active ? "AI 推流播放中" : "AI 推流已结束");
}

void MusicPage::SetViewVisible(View view) {
    if (list_view_ != nullptr) {
        if (view == View::kList) {
            lv_obj_remove_flag(list_view_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(list_view_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (local_view_ != nullptr) {
        if (view == View::kLocal) {
            lv_obj_remove_flag(local_view_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(local_view_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (stream_view_ != nullptr) {
        if (view == View::kStream) {
            lv_obj_remove_flag(stream_view_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(stream_view_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void MusicPage::SetLabelIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr || text == nullptr) {
        return;
    }
    if (std::strcmp(lv_label_get_text(label), text) == 0) {
        return;  // 值未变：不制造脏区（1-bit 屏每脏区一次整屏推送）
    }
    lv_label_set_text(label, text);
}

uint32_t MusicPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

void MusicPage::TickTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<MusicPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr) {
        return;
    }
    self->rhythm_.Tick(self->NowMs());  // 超时判定比 1Hz OnRedraw 更精确
    self->Refresh();                     // 快照轮询 + 视图仲裁 + 闪烁相位
}

}  // namespace rlcd_ui
