// 模拟器截图集导出工具（工单 18）：逐页 + 关键状态导出 400×300 PNG 到指定目录。
//
// 与渲染快照测试（tests/test_sim_render.cc）同源：SimApp + Mock 注入 + 同一份
// 页面源码；差异是本工具不断言，只按脚本走查全部 16 个注册页与关键状态
//（主页两态 / 删除节奏闪烁 / 天气极值 / 月历反白 / 日视图时间线 / 音乐双模式 /
// 备忘列表 / 按键反馈瞬时态），供 docs/screenshots/ 设计基线存档（v1.2 起含工单
// 43/44/45/46/48 视觉演化：主页仪表盘、天气 v2 折线图、世界时钟昼夜地图、全页
// 反色状态栏；v1.2+ 含工单 52/53 主页横幅 v2 九格阵与工单 54 按键反馈）。
// 产物入库后勿手改；重新生成：
//   cmake --build sim/build/native --target rlcd_sim_shots
//   sim\build\native\rlcd_sim_shots.exe <输出目录>
//
// 命名约定：NN_页面[_状态].png（NN = 主菜单槽位序 + 追加页序，便于按序浏览）。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"

namespace {

using rlcd_sim::SimApp;

uint32_t g_t = 0;
std::string g_out = ".";
int g_ok = 0;
int g_fail = 0;

// 推进 frames 帧，每帧 33ms（LV_DEF_REFR_PERIOD，与渲染测试同参数）
void Pump(SimApp& app, int frames) {
    for (int i = 0; i < frames; ++i) {
        g_t += 33;
        app.Step(g_t);
    }
}

void ShortPress(SimApp& app, rlcd_ui::Key key) {
    g_t += 10; app.PressDown(key, g_t);
    g_t += 60; app.PressUp(key, g_t);
    Pump(app, 15);  // 双击窗口(400ms)期满，松手短按生效
}

void LongPress(SimApp& app, rlcd_ui::Key key) {
    app.PressDown(key, g_t);
    Pump(app, 25);  // ~825ms：超过双键统一 550ms 长按阈值
    app.PressUp(key, g_t);
    Pump(app, 3);
}

// 窗口内第二击按下即发 DoubleClick（key_state_machine 语义，渲染测试同款时序）
void DoublePress(SimApp& app, rlcd_ui::Key key) {
    g_t += 10; app.PressDown(key, g_t);
    g_t += 60; app.PressUp(key, g_t);
    Pump(app, 4);
    g_t += 100;
    app.PressDown(key, g_t);
    Pump(app, 2);
    app.PressUp(key, g_t);
    Pump(app, 6);
}

bool Shot(SimApp& app, const char* name, int settle_frames = 6) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) g_out = argv[1];
    // 时区固定 CST-8（与设备默认一致）：月历"今天"标记/分钟窗确定性，不随宿主机漂移
#ifdef _WIN32
    _putenv_s("TZ", "CST-8");
    _tzset();
#else
    setenv("TZ", "CST-8", 1);
    tzset();
#endif

    SimApp app;
    app.Init(0);

    // ---- 01/02 主菜单（滑动默认 + 网格排布）----
    // 工单 43 起开机直达主页仪表盘 → 先显式回菜单再截两排布
    app.router().NavigateTo("menu");
    Pump(app, 20);  // 开机弹簧动画落定
    Shot(app, "01_menu_slide.png");
    app.mocks().settings.SetString("ui", "menu_layout", "grid");
    app.menu().ReloadLayoutFromSettings();
    Pump(app, 10);
    Shot(app, "02_menu_grid.png");
    app.mocks().settings.SetString("ui", "menu_layout", "slide");
    app.menu().ReloadLayoutFromSettings();
    Pump(app, 10);

    // ---- 03 AI 对话页（播报中 + 表情 + 两条转录）----
    {
        auto& feed = app.mocks().chat;
        feed.Clear();
        feed.PushMessage("user", "今天天气怎么样？");
        feed.PushMessage("assistant", "上海今天多云，12℃，体感 4℃，东北风 33 公里/时。");
        feed.SetEmotion("happy");
        feed.SetState(rlcd_ui::ChatState::kSpeaking);
        app.router().NavigateTo("chat");
        Shot(app, "03_chat.png");
        feed.SetState(rlcd_ui::ChatState::kIdle);
    }

    // ---- 04/05/06 天气（默认数据 / 极值 / 未配 Key 引导页）----
    app.router().NavigateTo("weather");
    Shot(app, "04_weather.png");
    {
        rlcd_ui::WeatherNow extreme = app.mocks().weather.GetNow();
        extreme.city = "呼伦贝尔市";
        extreme.text = "暴风雪";
        extreme.temp_c = -30.0f;
        extreme.feels_like_c = -41.0f;
        extreme.humidity_percent = 8;
        extreme.uv_index = 1;
        extreme.wind_dir = "西北";
        extreme.wind_speed_kmh = 88.0f;
        extreme.sunrise = "07:58";
        extreme.sunset = "15:41";
        extreme.update_time = "08:00";
        extreme.icon_code = 499;
        app.mocks().weather.SetNow(extreme);
        std::vector<rlcd_ui::WeatherForecastDay> fc = app.mocks().weather.GetForecast();
        if (!fc.empty()) {
            fc[0].text_day = "暴风雪";
            fc[0].temp_min_c = -35.0f;
            fc[0].temp_max_c = -30.0f;
            fc[0].icon_code = 499;
        }
        if (fc.size() >= 2) {
            fc[1].text_day = "酷热";
            fc[1].temp_min_c = 32.0f;
            fc[1].temp_max_c = 43.0f;
            fc[1].icon_code = 100;
        }
        app.mocks().weather.SetForecast(fc);
        app.router().NavigateTo("menu");
        Pump(app, 4);
        app.router().NavigateTo("weather");  // 驱逐重建 → OnEnter 重读极值数据
        Shot(app, "05_weather_extremes.png");
    }
    {
        // 引导页（未配置 Key）：valid=false + configured=false
        rlcd_ui::WeatherNow none;
        app.mocks().weather.SetNow(none);
        app.mocks().weather.SetForecast({});
        app.mocks().weather.SetConfigured(false);
        app.router().NavigateTo("menu");
        Pump(app, 4);
        app.router().NavigateTo("weather");  // 驱逐重建 → 引导态
        Shot(app, "06_weather_guide.png");
        // 还原默认假数据（后续页与 Mock 复位一致）
        app.mocks().weather = rlcd_sim::MockWeather();
    }

    // ---- 07 世界时钟（固定时刻：北京 20:00 / 柏林夏令 14:00）----
    app.mocks().clock.SetUnixSeconds(1782907200);  // 2026-07-01T12:00:00Z
    app.router().NavigateTo("worldclock");
    Shot(app, "07_worldclock.png");

    // ---- 08/09 月历（收起默认态 / 展开 imminent 反白；固定时钟确定性；
    //      工单 41 R2：日程条默认收起，09 经 KEY 双击展开）----
    // 2026-12-05 10:30 CST：默认假日程"晨会 09:00"已过 → 无 imminent 提示
    app.mocks().clock.SetUnixSeconds(1796430600 + 7200);
    app.router().NavigateTo("calendar");
    Shot(app, "08_calendar.png");
    // 2026-12-05 08:30 CST：晨会 30 分钟后开始 → 标题反白紧凑行 + 展开后行 0 反白
    app.mocks().clock.SetUnixSeconds(1796430600);
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo("calendar");
    Pump(app, 4);
    DoublePress(app, rlcd_ui::Key::kUser);  // 展开日程条（imminent 行 0 反白）
    Shot(app, "09_calendar_imminent.png");
    DoublePress(app, rlcd_ui::Key::kUser);  // 收起还原（后续页从默认态开始）

    // ---- 10/11 设置（列表 / 编辑态）----
    app.mocks().clock.SetUnixSeconds(-1);  // 还原跟随宿主墙钟
    app.router().NavigateTo("settings");
    Shot(app, "10_settings_list.png");
    LongPress(app, rlcd_ui::Key::kUser);   // 进入 row0（音量）编辑态
    ShortPress(app, rlcd_ui::Key::kUser);  // +5，编辑值变化可见
    Shot(app, "11_settings_edit.png");
    LongPress(app, rlcd_ui::Key::kBoot);   // 取消编辑回列表（本页消费）
    Pump(app, 4);

    // ---- 12/13 番茄钟（空闲预览 / 运行中走秒）----
    app.router().NavigateTo("pomodoro");
    Shot(app, "12_pomodoro_idle.png");
    app.mocks().pomodoro.Start(25, true);
    g_t += 65000; app.Step(g_t);  // 走秒 65s（Mock 时钟域）
    Pump(app, 4);
    Shot(app, "13_pomodoro_running.png");
    app.mocks().pomodoro.Stop();

    // ---- 14/15/16/17 音乐（列表 / 本地播放 / 推流歌词 / 删除节奏闪烁）----
    app.router().NavigateTo("music");
    Shot(app, "14_music_list.png");
    // KEY 双击 = 播放选中曲 → 本地播放视图；拨钟 30s 让进度可见
    DoublePress(app, rlcd_ui::Key::kUser);
    g_t += 30000; app.Step(g_t);
    Pump(app, 4);
    Shot(app, "15_music_local_play.png");
    // 回列表后推流演示：边沿自动切歌词视图（=语音"放首歌"）
    LongPress(app, rlcd_ui::Key::kUser);  // 播放视图 KEY 长按 = 回列表（播放继续）
    Pump(app, 4);
    app.mocks().music_feed.StartStreamDemo();
    Pump(app, 2);                // 锚定演示时间线起点（demo_t0 = 首帧 Tick）
    g_t += 8000; app.Step(g_t);  // 演示时间线推进：歌词/进度非零
    Shot(app, "16_music_stream_lyrics.png", 10);
    app.mocks().music_feed.StopStreamDemo();
    app.mocks().music.Stop();
    // 删除节奏：回列表 → KEY 长按进待删 → 闪烁"反白"半周期内截帧（<250ms）
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo("music");
    Pump(app, 6);
    LongPress(app, rlcd_ui::Key::kUser);  // 进待删（选中行闪烁）
    Shot(app, "17_music_delete_pending.png", 2);
    ShortPress(app, rlcd_ui::Key::kBoot);  // 取消待删（不真删）
    Pump(app, 4);

    // ---- 18/19 录音机（列表 / 录音视图电平条+走时）----
    {
        auto mk_entry = [](const char* n, uint32_t dur, uint32_t size) {
            rlcd_ui::RecordingEntry e;
            e.name = n; e.duration_seconds = dur; e.size_bytes = size;
            return e;
        };
        app.mocks().recorder.SeedEntries({
            mk_entry("rec_0001.wav", 3, 44 + 96000),
            mk_entry("rec_0002.wav", 83, 44 + 2656000),
            mk_entry("rec_0003.wav", 600, 44 + 19200000),
        });
        app.router().NavigateTo("recorder");
        Shot(app, "18_recorder_list.png");
        std::string msg;
        app.mocks().recorder.StartRecording(&msg);
        app.mocks().recorder.SetLevel(70);
        g_t += 5000; app.Step(g_t);  // 走时 5s
        Shot(app, "19_recorder_recording.png", 10);
        app.mocks().recorder.StopRecording();
        Pump(app, 4);
    }

    // ---- 20/21/22 图片浏览（列表 / photo 查看·自动 Floyd / lines 查看·自动 Bayer）----
    app.mocks().pics.Reset();
    app.mocks().pics.SetSdPresent(true);
    app.router().NavigateTo("pics");
    Shot(app, "20_pics_list.png");
    // fixture 升序：big(0) broken(1) lines(2) photo(3) tiny(4)
    ShortPress(app, rlcd_ui::Key::kBoot);
    ShortPress(app, rlcd_ui::Key::kBoot);
    ShortPress(app, rlcd_ui::Key::kBoot);   // → photo(3)
    DoublePress(app, rlcd_ui::Key::kUser);  // 打开查看（自动判别 = Floyd）
    Shot(app, "21_pics_view_photo_floyd.png", 8);
    LongPress(app, rlcd_ui::Key::kBoot);    // 查看态 BOOT 长按 = 回列表（本页消费）
    Pump(app, 4);
    ShortPress(app, rlcd_ui::Key::kUser);   // → lines(2)
    DoublePress(app, rlcd_ui::Key::kUser);  // 打开查看（自动判别 = Bayer）
    Shot(app, "22_pics_view_lines_bayer.png", 8);

    // ---- 23 Web 配置页（URL + 二维码；模拟器为占位 URL，仅真机可访问）----
    {
        std::string msg;
        app.mocks().webcfg.Open(&msg);
        app.router().NavigateTo("webcfg");
        Shot(app, "23_webcfg_qr.png");
        app.mocks().webcfg.Close();
    }

    // ---- 24/25/26 框架示范页（hello / listdemo / listdemo 删除节奏闪烁）----
    app.router().NavigateTo("hello");
    ShortPress(app, rlcd_ui::Key::kBoot);  // 计数 +1（页面活性可见）
    Shot(app, "24_hello.png");
    app.router().NavigateTo("listdemo");
    Shot(app, "25_listdemo.png");
    LongPress(app, rlcd_ui::Key::kUser);   // 进待删（闪烁"反白"半周期内截帧）
    Shot(app, "26_listdemo_delete_pending.png", 2);
    ShortPress(app, rlcd_ui::Key::kBoot);  // 取消待删
    Pump(app, 4);

    // ---- 27/28 日视图（工单 41）：时间线常规态（当前时间线+反白块+全天区）/
    //      滚动态（重叠对并排 2 车道）。入口走真实路径：月历 KEY 长按跳转。
    {
        auto mk_ev = [](int y, int mo, int d, int h, int mi, const char* c) {
            rlcd_ui::CalendarEvent e;
            e.year = y; e.month = mo; e.day = d; e.hour = h; e.minute = mi;
            e.content = c;
            return e;
        };
        app.mocks().clock.SetUnixSeconds(1796430600);  // 2026-12-05 08:30 CST
        app.mocks().calendar.SetEvents({
            mk_ev(2026, 12, 5, 9, 0, "晨会"),          // +30min → 反白
            mk_ev(2026, 12, 5, 14, 0, "评审会"),
            mk_ev(2026, 12, 5, 14, 15, "并行讨论"),    // 重叠对 → 并排
            mk_ev(2026, 12, 5, 20, 0, "跨窗长日程"),
            mk_ev(2026, 12, 5, 23, 45, "深夜"),        // 日末裁剪
            mk_ev(2026, 12, 5, -1, -1, "大雪节气"),    // 全天区
            mk_ev(2026, 12, 7, 14, 30, "他日干扰"),
        });
        app.router().NavigateTo("calendar");
        Pump(app, 6);
        LongPress(app, rlcd_ui::Key::kUser);  // 月历 → 日视图（目标 = 今天）
        Shot(app, "27_dayview_today.png", 8);
        DoublePress(app, rlcd_ui::Key::kUser);  // 滚动两档（329→509→689）：
        DoublePress(app, rlcd_ui::Key::kUser);  // 14:00/14:15 并排入窗
        Shot(app, "28_dayview_scrolled.png", 6);
        app.mocks().clock.SetUnixSeconds(-1);   // 还原跟随宿主墙钟
    }

    // ---- 29/30 主页仪表盘（工单 43/48）：空闲大钟态 / 对话小态 ----
    // 演示数据与 t43/t48 验收工具同源：2026-12-13 14:30 周日 + 15:00 开会
    //（imminent 反白）+ 备忘 4 未完成 1 已完成 + 苏州 晴 25° 日出日落——
    // 固定时钟，横幅时钟/日期行/备忘区确定性
    {
        app.mocks().clock.SetUnixSeconds(1797143400);  // 2026-12-13 14:30 CST
        app.mocks().clock.SetTimeSynced(true);
        auto mk_ev = [](int y, int mo, int d, int h, int mi, const char* c) {
            rlcd_ui::CalendarEvent e;
            e.year = y; e.month = mo; e.day = d; e.hour = h; e.minute = mi;
            e.content = c;
            return e;
        };
        app.mocks().calendar.SetEvents({
            mk_ev(2026, 12, 13, 15, 0, "开会"),
            mk_ev(2026, 12, 14, 9, 0, "牙医"),
            mk_ev(2026, 12, 20, -1, -1, "年终评审"),
        });
        app.mocks().memo.SetItems({
            {"给妈打电话", false},
            {"买牛奶", false},
            {"取快递", false},
            {"缴费", false},
            {"交周报", true},
        });
        rlcd_ui::WeatherNow w;
        w.city = "苏州"; w.text = "晴"; w.temp_c = 25.0f; w.feels_like_c = 24.0f;
        w.humidity_percent = 55; w.uv_index = 3; w.wind_dir = "东南风";
        w.wind_speed_kmh = 12; w.sunrise = "06:32"; w.sunset = "17:45"; w.valid = true;
        // 工单 53 三字段（缺省 -1 逐项降级 → 格阵不全）：演示值取测试 fixture 同款
        w.pressure_hpa = 1018; w.visibility_km = 25; w.cloud_percent = 40;
        app.mocks().weather.SetNow(w);
        app.router().NavigateTo("home");
        app.home().InvalidateData();
        auto& home_feed = app.mocks().chat;
        home_feed.Clear();  // 清掉 03 对话页演示残留（对齐 t43/t48 纯净转录）
        Shot(app, "29_home_idle.png", 12);
        // 对话小态：聆听中 + happy 胶囊眼 + 两条转录（主页即对话页，工单 43）
        home_feed.SetState(rlcd_ui::ChatState::kListening);
        home_feed.SetEmotion("happy");
        home_feed.PushMessage("user", "今天有什么安排？");
        home_feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
        Shot(app, "30_home_chat.png", 14);
        home_feed.SetState(rlcd_ui::ChatState::kIdle);
        home_feed.Clear();

        // ---- 31 备忘 App（工单 43）：列表态（4 未完成 + 1 已完成删除线）----
        app.router().NavigateTo("memo");
        Shot(app, "31_memo_list.png");
        app.mocks().clock.SetUnixSeconds(-1);  // 还原跟随宿主墙钟
    }

    // ---- 32/33 按键视觉反馈（工单 54 终态：K 左 165 / B 右 255）----
    // 瞬时态定格：长按词牌阈值瞬间浮出悬停 500ms、双击双脉冲 300ms——在语义
    // 事件后窗口内截帧即确定（仿真帧步钟 + 固定 Mock 时钟，无宿主机漂移）
    {
        // 32：天气页 KEY 长按 = 凸起压顶点呼吸 + REFRESH 词牌（同瞬动作 = 刷新，
        //     Mock 无挂钩零副作用）
        app.mocks().clock.SetUnixSeconds(1796428800);  // 2026-12-05 08:00 北京
        app.mocks().clock.SetTimeSynced(true);
        app.router().NavigateTo("weather");
        Pump(app, 45);  // 状态栏中区跟 1Hz OnRedraw
        app.PressDown(rlcd_ui::Key::kUser, g_t);
        Pump(app, 24);  // ~792ms：阈值 550ms 已发 LongPress，牌(悬停 500ms)在寿
        Shot(app, "32_key_feedback_longpress.png", 0);
        app.PressUp(rlcd_ui::Key::kUser, g_t);
        Pump(app, 20);  // 弹簧回弹 + 牌自然到期

        // 33：月历 KEY 双击 = 日程条展开（同 09 路径）+ 双脉冲 + BAR 词牌；
        //     第二击按住截帧 → 脉冲(300ms 窗内) + 牌 + 按住凸起同框
        app.mocks().clock.SetUnixSeconds(1796430600);  // 2026-12-05 08:30
        app.router().NavigateTo("calendar");
        Pump(app, 45);
        g_t += 10; app.PressDown(rlcd_ui::Key::kUser, g_t);
        g_t += 60; app.PressUp(rlcd_ui::Key::kUser, g_t);
        Pump(app, 4);
        g_t += 100;
        app.PressDown(rlcd_ui::Key::kUser, g_t);  // 窗口内第二击按下 = DoubleClick
        Pump(app, 6);                             // ~198ms：脉冲窗内 + 牌在寿
        Shot(app, "33_key_feedback_double.png", 0);
        app.PressUp(rlcd_ui::Key::kUser, g_t);
        Pump(app, 20);
        app.mocks().clock.SetUnixSeconds(-1);  // 还原跟随宿主墙钟
    }

    // ---- 收尾：回主菜单 ----
    app.router().NavigateTo("menu");
    Pump(app, 10);

    std::printf("\n截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
