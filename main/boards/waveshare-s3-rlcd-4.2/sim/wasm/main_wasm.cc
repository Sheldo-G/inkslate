// WASM 浏览器模拟器入口（工单 03 主交付物）。
//
// 结构：SimApp（sim/core，与 SDL/Win32/宿主测试同一份）+ Emscripten 主循环 +
// JS 桥（键盘原始事件注入 / 帧缓冲读出 / Mock 数据注入 / 页面导航）。
// PNG 导出由 index.html 的 canvas.toBlob 完成（不经 C++）。
#include <cstdint>
#include <emscripten.h>

#include "sim/core/sim_app.h"

namespace {
rlcd_sim::SimApp* g_app = nullptr;
}  // namespace

// 主循环归属：浏览器 RAF（index.html）每帧调 sim_frame() → Step → JS 读帧缓冲重绘。
// C++ 不自建 emscripten_set_main_loop，避免双循环；main 只做组装，返回后运行时保活。
int main() {
    g_app = new rlcd_sim::SimApp();
    g_app->Init(static_cast<uint32_t>(emscripten_get_now()));
    return 0;
}

// ==================== JS 桥（index.html 经 ccall/直接调用） ====================
extern "C" {

// 推进一帧（由 JS RAF 驱动；返回后 JS 读帧缓冲重绘 canvas）
EMSCRIPTEN_KEEPALIVE
void sim_frame() {
    g_app->Step(static_cast<uint32_t>(emscripten_get_now()));
}

// 帧缓冲指针：400×300 字节，0=黑 255=白（Init 后稳定不变）
EMSCRIPTEN_KEEPALIVE
uintptr_t sim_get_fb_ptr() {
    return reinterpret_cast<uintptr_t>(g_app->framebuffer());
}

// 键盘原始事件：key 0=BOOT 1=KEY（语义事件由 KeyStateMachine 产出）
EMSCRIPTEN_KEEPALIVE
void sim_key_down(int key) {
    g_app->PressDown(key == 0 ? rlcd_ui::Key::kBoot : rlcd_ui::Key::kUser,
                 g_app->sim_millis());
}

EMSCRIPTEN_KEEPALIVE
void sim_key_up(int key) {
    g_app->PressUp(key == 0 ? rlcd_ui::Key::kBoot : rlcd_ui::Key::kUser,
               g_app->sim_millis());
}

// 工单 63：触摸注入（index.html canvas 指针事件折算后送入；down=1 按下/移动
// 帧、0 抬起帧——手势判定在 C++ 侧同源 TouchGestureModel，JS 零手势逻辑）
EMSCRIPTEN_KEEPALIVE
void sim_touch(int down, int x, int y) {
    g_app->TouchSample(x, y, down != 0, g_app->sim_millis());
}

// ===== Mock 数据注入（与原生/宿主测试同一 MockServices） =====
EMSCRIPTEN_KEEPALIVE
void sim_set_battery(int level, int charging) {
    g_app->mocks().battery.Set(level, charging != 0);
}

// 工单 35：状态栏环境温湿度 / WiFi 连接态注入（浏览器走查状态栏三区）
EMSCRIPTEN_KEEPALIVE
void sim_set_env(double temp_c, double humidity_percent) {
    g_app->mocks().env.Set(static_cast<float>(temp_c),
                           static_cast<float>(humidity_percent));
    g_app->mocks().env.SetValid(true);
}

EMSCRIPTEN_KEEPALIVE
void sim_set_wifi(int connected) {
    g_app->mocks().system.SetWifiConnected(connected != 0);
}

// 工单 46：PageChrome 反色状态栏 WiFi 三态注入（0=off 无WiFi / 1=low 弱信号 / 2=good）
EMSCRIPTEN_KEEPALIVE
void sim_set_wifi_level(int level) {
    rlcd_ui::WifiLevel lv = rlcd_ui::WifiLevel::kGood;
    if (level <= 0) {
        lv = rlcd_ui::WifiLevel::kOff;
    } else if (level == 1) {
        lv = rlcd_ui::WifiLevel::kLow;
    }
    g_app->mocks().system.SetWifiLevel(lv);
}

EMSCRIPTEN_KEEPALIVE
void sim_set_weather_now(const char* city, const char* text, double temp_c,
                         double feels_like_c, int humidity, int uv_index,
                         const char* wind_dir, double wind_kmh,
                         const char* sunrise, const char* sunset) {
    rlcd_ui::WeatherNow now;
    now.city = city ? city : "";
    now.text = text ? text : "";
    now.temp_c = static_cast<float>(temp_c);
    now.feels_like_c = static_cast<float>(feels_like_c);
    now.humidity_percent = humidity;
    now.uv_index = uv_index;
    now.wind_dir = wind_dir ? wind_dir : "";
    now.wind_speed_kmh = static_cast<float>(wind_kmh);
    now.sunrise = sunrise ? sunrise : "";
    now.sunset = sunset ? sunset : "";
    now.valid = true;
    g_app->mocks().weather.SetNow(now);
}

// 工单 40：更新时间戳注入（fetched_unix + 兜底 hhmm；fetched<=0 = 未知时刻）。
// 六态走查：当天新鲜 / 当天缓存(>35min) / 跨日 / 跨月 / 缓存超 24h / 未同步。
EMSCRIPTEN_KEEPALIVE
void sim_set_weather_fetched(double fetched_unix, const char* update_hhmm) {
    rlcd_ui::WeatherNow now = g_app->mocks().weather.GetNow();
    now.fetched_unix = static_cast<int64_t>(fetched_unix);
    now.update_time = update_hhmm ? update_hhmm : "";
    g_app->mocks().weather.SetNow(now);
}

EMSCRIPTEN_KEEPALIVE
void sim_clear_forecast() {
    g_app->mocks().weather.SetForecast({});
}

// 工单 12：降级/刷新态注入（浏览器走查引导页与"更新中"标记）
EMSCRIPTEN_KEEPALIVE
void sim_clear_weather_now() {
    rlcd_ui::WeatherNow none;  // valid=false
    g_app->mocks().weather.SetNow(none);
}

EMSCRIPTEN_KEEPALIVE
void sim_set_weather_configured(int configured) {
    g_app->mocks().weather.SetConfigured(configured != 0);
}

EMSCRIPTEN_KEEPALIVE
void sim_set_weather_refreshing(int refreshing) {
    g_app->mocks().weather.SetRefreshing(refreshing != 0);
}

EMSCRIPTEN_KEEPALIVE
void sim_add_forecast_day(int year, int month, int day, const char* text_day,
                          double temp_min, double temp_max, int icon_code) {
    auto forecast = g_app->mocks().weather.GetForecast();
    rlcd_ui::WeatherForecastDay d;
    d.year = year; d.month = month; d.day = day;
    d.text_day = text_day ? text_day : "";
    d.temp_min_c = static_cast<float>(temp_min);
    d.temp_max_c = static_cast<float>(temp_max);
    d.icon_code = icon_code;
    forecast.push_back(d);
    g_app->mocks().weather.SetForecast(forecast);
}

// 工单 44：24h 逐小时数据注入（折线图面板预设用；逐条追加，先 clear 再灌）
EMSCRIPTEN_KEEPALIVE
void sim_add_weather_hour(int hour, double temp_c, int pop, int icon_code, const char* text) {
    auto hourly = g_app->mocks().weather.GetHourly();
    rlcd_ui::WeatherHour h;
    h.hour = hour;
    h.temp_c = static_cast<float>(temp_c);
    h.pop = pop;
    h.icon_code = icon_code;
    h.text = text ? text : "";
    hourly.push_back(h);
    g_app->mocks().weather.SetHourly(hourly);
}

EMSCRIPTEN_KEEPALIVE
void sim_clear_weather_hours() {
    g_app->mocks().weather.SetHourly({});
}

// 墙钟注入：unix 秒（<0 = 恢复跟随宿主真实时钟）；synced 0/1
EMSCRIPTEN_KEEPALIVE
void sim_set_unix_time(double unix_seconds) {
    g_app->mocks().clock.SetUnixSeconds(static_cast<int64_t>(unix_seconds));
}

EMSCRIPTEN_KEEPALIVE
void sim_set_time_synced(int synced) {
    g_app->mocks().clock.SetTimeSynced(synced != 0);
}

EMSCRIPTEN_KEEPALIVE
void sim_clear_events() {
    g_app->mocks().calendar.Clear();
}

EMSCRIPTEN_KEEPALIVE
void sim_add_event(int year, int month, int day, int hour, int minute,
                   const char* content) {
    rlcd_ui::CalendarEvent ev;
    ev.year = year; ev.month = month; ev.day = day;
    ev.hour = hour; ev.minute = minute;  // -1 = 全天条目
    ev.content = content ? content : "";
    g_app->mocks().calendar.Add(ev);
}

// ===== 导航（对位工单 05 的 MCP/串口/Web 同一投递入口） =====
EMSCRIPTEN_KEEPALIVE
void sim_navigate(const char* page_id) {
    g_app->router().NavigateTo(page_id);
}

EMSCRIPTEN_KEEPALIVE
void sim_go_back() {
    g_app->router().GoBack();
}

// 回主菜单（工单 30）：与 MCP self.ui.home / 串口 home / BOOT 长按兜底同一 GoHome
EMSCRIPTEN_KEEPALIVE
void sim_go_home() {
    g_app->router().GoHome();
}

// ===== 番茄钟（工单 13）：驱动与页面同源的 MockPomodoro =====
// start 对位 MCP self.pomodoro.start 的完整行为：启动倒计时 + 自动跳转番茄钟页
EMSCRIPTEN_KEEPALIVE
void sim_pomodoro_start(int minutes, int white_noise) {
    g_app->mocks().pomodoro.Start(minutes, white_noise != 0);
    g_app->router().NavigateTo(rlcd_ui::PomodoroPage::kPageId);
}

EMSCRIPTEN_KEEPALIVE
void sim_pomodoro_stop() {
    g_app->mocks().pomodoro.Stop();
}

EMSCRIPTEN_KEEPALIVE
void sim_pomodoro_pause() {
    g_app->mocks().pomodoro.TogglePause();
}

// SD 卡白噪音可用性注入（false = 走降级提示路径）
EMSCRIPTEN_KEEPALIVE
void sim_pomodoro_sd(int available) {
    g_app->mocks().pomodoro.SetSdAvailable(available != 0);
}

// ===== 图片浏览（工单 17）=====
// SD 卡在位注入：false = 无卡降级（列表页显示"未检测到 SD 卡"，查看不可达）
EMSCRIPTEN_KEEPALIVE
void sim_pics_sd(int present) {
    g_app->mocks().pics.SetSdPresent(present != 0);
}

// 恢复内置 fixture（photo/lines/tiny/big/broken）：删除节奏走查后复位
EMSCRIPTEN_KEEPALIVE
void sim_pics_reset() {
    g_app->mocks().pics.Reset();
}

// 模拟时间加速倍率：×60 时 25 分钟倒计时 25 秒走完（浏览器全流程走查用）
EMSCRIPTEN_KEEPALIVE
void sim_time_scale(double scale) {
    g_app->SetTimeScale(static_cast<float>(scale));
}

// 主菜单排布切换（工单 05）：与控制面 `menuview slide|grid` 同一路径——
// 写 SettingsStore + PostTask 投递 UI 线程重读应用（浏览器验收用）
EMSCRIPTEN_KEEPALIVE
void sim_menu_layout(int grid) {
    g_app->mocks().settings.SetString("ui", "menu_layout", grid ? "grid" : "slide");
    rlcd_sim::SimApp* app = g_app;
    g_app->router().PostTask([app] { app->menu().ReloadLayoutFromSettings(); });
}

// 世界时钟三城市注入（工单 11）：与控制面 self.clock.set_cities / 串口 clock cities
// 同一路径——写 SettingsStore（ns=ui key=clock.city1..3）+ PostTask 投递页面重读
EMSCRIPTEN_KEEPALIVE
void sim_clock_cities(const char* c1, const char* c2, const char* c3) {
    g_app->mocks().settings.SetString("ui", "clock.city1", c1 ? c1 : "");
    g_app->mocks().settings.SetString("ui", "clock.city2", c2 ? c2 : "");
    g_app->mocks().settings.SetString("ui", "clock.city3", c3 ? c3 : "");
    rlcd_sim::SimApp* app = g_app;
    g_app->router().PostTask([app] { app->worldclock().ReloadCities(); });
}

// ===== AI 对话 Mock（工单 06：ChatFeed 注入 + 脚本化演示对话） =====
// 状态：0=idle 1=connecting 2=listening 3=thinking 4=speaking
EMSCRIPTEN_KEEPALIVE
void sim_chat_set_state(int state) {
    using rlcd_ui::ChatState;
    ChatState s = ChatState::kIdle;
    switch (state) {
        case 1: s = ChatState::kConnecting; break;
        case 2: s = ChatState::kListening; break;
        case 3: s = ChatState::kThinking; break;
        case 4: s = ChatState::kSpeaking; break;
        default: break;
    }
    g_app->mocks().chat.SetState(s);
}

EMSCRIPTEN_KEEPALIVE
void sim_chat_set_emotion(const char* emotion) {
    g_app->mocks().chat.SetEmotion(emotion ? emotion : "neutral");
}

// role: "user" / "assistant" / "system"
EMSCRIPTEN_KEEPALIVE
void sim_chat_push_message(const char* role, const char* text) {
    g_app->mocks().chat.PushMessage(role ? role : "system", text ? text : "");
}

EMSCRIPTEN_KEEPALIVE
void sim_chat_clear() {
    g_app->mocks().chat.Clear();
}

// 脚本化演示对话（9 秒时间线：连接→聆听→ASR→思考→TTS 两句→待机）
EMSCRIPTEN_KEEPALIVE
void sim_chat_demo() {
    g_app->mocks().chat.StartDemo();
}

// 打断演示对话（对齐真机 AbortSpeaking → idle）
EMSCRIPTEN_KEEPALIVE
void sim_chat_abort() {
    g_app->mocks().chat.AbortDemo();
}

// ===== 音乐 App（工单 15）：本地音源 + AI 推流脚本注入 =====
// 推流演示对位真机"对小智说放首歌"：PlayMusicFromUrl → SwitchToMusicPage
//（导航进音乐页，页面边沿检测自动切歌词视图）→ 40s 脚本（歌词滚动+进度）→
// 自然结束 GoBack（SimApp 接线，对位 SwitchToWeatherPage）。
EMSCRIPTEN_KEEPALIVE
void sim_music_stream_demo() {
    g_app->mocks().music_feed.StartStreamDemo();
    g_app->router().NavigateTo(rlcd_ui::MusicPage::kPageId);
}

// 打断推流（对位 Application::StopMusicPlayback / 对话打断）
EMSCRIPTEN_KEEPALIVE
void sim_music_stream_stop() {
    g_app->mocks().music_feed.StopStreamDemo();
}

// SD 卡就绪注入（false = 无卡降级空态走查）
EMSCRIPTEN_KEEPALIVE
void sim_music_sd(int ready) {
    g_app->mocks().music.SetSdReady(ready != 0);
}

// 本地播放控制（对位串口 music play/pause/next/stop 命令）
EMSCRIPTEN_KEEPALIVE
void sim_music_play(int index) {
    g_app->mocks().music.PlayAt(static_cast<size_t>(index));
    g_app->router().NavigateTo(rlcd_ui::MusicPage::kPageId);
}

EMSCRIPTEN_KEEPALIVE
void sim_music_pause() {
    g_app->mocks().music.TogglePause();
}

EMSCRIPTEN_KEEPALIVE
void sim_music_next() {
    g_app->mocks().music.Next();
}

EMSCRIPTEN_KEEPALIVE
void sim_music_stop() {
    g_app->mocks().music.Stop();
}

// 让路注入（模拟 AI 对话开始/结束 → 本地播放自动暂停/恢复，spec 用户故事 32）
EMSCRIPTEN_KEEPALIVE
void sim_music_yield(int yielded) {
    g_app->mocks().music.SetYielded(yielded != 0);
}

// 调试/验收用：Mock 调用计数（双击→ToggleChat 等语义事件的可观测证据）
EMSCRIPTEN_KEEPALIVE
int sim_debug_audio_toggles() {
    return g_app->mocks().audio.toggle_count();
}

// ===== 备忘（工单 43）：MockMemo 注入（对位 MCP self.memo.* / 串口 memo） =====
EMSCRIPTEN_KEEPALIVE
void sim_memo_add(const char* content) {
    g_app->mocks().memo.Add(content ? content : "");
}

// index 1 基（对位 self.memo.done 的序号语义）
EMSCRIPTEN_KEEPALIVE
void sim_memo_done(int index) {
    if (index >= 1) {
        g_app->mocks().memo.SetDone(static_cast<size_t>(index - 1), true);
    }
}

EMSCRIPTEN_KEEPALIVE
void sim_memo_clear() {
    g_app->mocks().memo.Clear();
}

// ===== b2 图标状态行条件态注入（工单 43） =====
// 录音机启停（对位串口 rec start/stop；启动不跳页——主页状态行走查用）
EMSCRIPTEN_KEEPALIVE
void sim_rec_start() {
    std::string msg;
    g_app->mocks().recorder.StartRecording(&msg);
}

EMSCRIPTEN_KEEPALIVE
void sim_rec_stop() {
    g_app->mocks().recorder.StopRecording();
}

// Web 配置服务开关（对位串口 webcfg on/off；不跳 webcfg 页）
EMSCRIPTEN_KEEPALIVE
void sim_webcfg_open() {
    std::string msg;
    g_app->mocks().webcfg.Open(&msg);
}

EMSCRIPTEN_KEEPALIVE
void sim_webcfg_close() {
    g_app->mocks().webcfg.Close();
}

// ===== 按键视觉反馈（工单 54）=====
// Round 2 固化终态（用户 2026-12-19 选定 A+P1+D2+呼吸开+K左B右）：无探索开关导出
// （43 R4 纪律——面板只留按住 B/K 走查，形态断言走渲染快照像素特征）。

}  // extern "C"
