#ifndef RLCD_UI_APPS_MUSIC_MODEL_H
#define RLCD_UI_APPS_MUSIC_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rlcd_ui {

// ==================== 音乐 App 双源模型（工单 15） ====================
//
// 两个音源共存于同一框架页 "music"（§2.7 槽位契约）：
// - 本地 SD 播放：/sdcard/music 下的 mp3/wav，列表选曲 + once/next/loop 模式；
//   业务内核 = MusicEngine（本文件，纯逻辑宿主可测），真机由
//   managers/music_player.cc 的解码任务驱动（白噪音播放同款模式：
//   esp_audio_simple_dec / WAV PCM16 → 重采样 → codec OutputData 直写），
//   模拟器由 MockMusicSource 挂 MockClock 驱动——两端共用同一状态机。
// - AI 推流播放：application.cc PlayMusicFromUrl 链路（服务器推流 + LRC 歌词），
//   数据经板级 Display 的 SetMusicInfo/SetMusicLyric/SetMusicProgress 桥接进
//   MusicFeed（真机 MusicFeedBridge / 模拟器 MockMusicFeed），页面只读快照。
//
// 互斥让路语义（spec 用户故事 32）：本地播放遇到"音频会话"（AI 对话
// Connecting/Listening/Speaking 或 AI 推流播放中）自动让路暂停，会话结束自动
// 恢复——与番茄钟白噪音让路先例同款（pomodoro_manager.cc WhiteNoiseTask）。
// 用户手动暂停优先于自动恢复（yielded 结束仍保持 kPaused）。

// ---------- 播放模式（spec 用户故事 30：once/next/loop） ----------
enum class MusicPlayMode : uint8_t {
    kOnce = 0,  // 单曲：当前曲播完即停
    kNext = 1,  // 顺序：自动切下一曲，列表末尾播完停止
    kLoop = 2,  // 循环：自动切下一曲，末尾回绕到第一首
};

// ---------- 本地播放状态 ----------
enum class LocalMusicState : uint8_t {
    kStopped = 0,
    kPlaying = 1,
    kPaused = 2,
};

// ---------- 本地播放快照（MusicSource::GetSnapshot，页面渲染唯一入口） ----------
struct LocalMusicSnapshot {
    LocalMusicState state = LocalMusicState::kStopped;
    MusicPlayMode mode = MusicPlayMode::kLoop;
    int track_index = -1;          // 正在播放/暂停的曲目下标；-1 = 无
    int selected = 0;              // 列表光标（页面导航/删除节奏的作用对象）
    size_t track_count = 0;
    uint32_t position_ms = 0;
    uint32_t duration_ms = 0;      // 0 = 未知（页面只显示已播时长，legacy 同款降级）
    bool yielded = false;          // 对话/推流让路中（自动暂停，会话结束自动恢复）
    std::string track_path;        // 当前曲目完整路径（页面经 DisplayName 展示）
};

// ---------- AI 推流快照（MusicFeed::GetStream） ----------
struct MusicStreamSnapshot {
    bool active = false;           // 推流播放进行中（真机 = Application::IsMusicPlaying）
    std::string title;
    std::string artist;
    std::string lyric;             // 原始歌词串："上一句\n当前句\n下一句"（页面 SplitLyric）
    uint32_t position_ms = 0;
    uint32_t duration_ms = 0;      // 0/1 = 无总时长（legacy SetMusicProgress 同语义）
};

// ---------- 本地音源抽象（对位 PomodoroSource 模式，构造注入） ----------
// 真机 = ui/host/device_services.cc DeviceMusic()（桥接 managers/music_player.cc：
// 解码任务/PSRAM 缓冲/语音态让路）；模拟器 = sim/core/mock_services MockMusicSource
// （MusicEngine + MockClock 惰性走时，可注入无卡降级）。
//
// 线程契约：GetSnapshot 任意线程可调（实现内部互斥，永不阻塞）；
// PlayAt/TogglePause/Next/Stop/DeleteAt 由页面在 UI 线程调用、串口命令在
// ui_console 任务调用（实现自身保证线程安全）；
// ListTracks/SdReady 含文件系统 IO，只允许低频调用（页面 OnEnter/串口 scan）。
class MusicSource {
public:
    virtual ~MusicSource() = default;
    virtual LocalMusicSnapshot GetSnapshot() = 0;
    // 重扫音乐目录并同步内部曲目列表，返回当前列表（完整路径；展示经 DisplayName）。
    virtual std::vector<std::string> ListTracks() = 0;
    // SD 卡就绪（已挂载）。含 IO，低频调用（页面进入时缓存）。
    virtual bool SdReady() = 0;
    virtual void PlayAt(size_t index) = 0;   // 越界忽略
    virtual void TogglePause() = 0;
    virtual void Next() = 0;                 // 手动下一曲（回绕；停止态 = 播放选中曲）
    virtual void Stop() = 0;
    virtual void MoveSelection(int delta) = 0;  // 列表光标移动（环绕；空列表 no-op）
    virtual MusicPlayMode GetMode() = 0;
    virtual void SetMode(MusicPlayMode mode) = 0;
    // 删除曲目（真机 = 删文件；正在播放的曲目先停止）。false = 越界/删除失败。
    virtual bool DeleteAt(size_t index) = 0;
};

// ---------- AI 推流数据源抽象 ----------
// 真机 = MusicFeedBridge（板级 Display 的 SetMusicInfo/SetMusicLyric/
// SetMusicProgress 桥接推入缓存；active 直读 Application::IsMusicPlaying）。
// 模拟器 = MockMusicFeed（脚本化推流演示 + 手动注入面）。
// 线程契约：getter 返回缓存快照（内部互斥），任意线程可调、永不阻塞。
class MusicFeed {
public:
    virtual ~MusicFeed() = default;
    virtual MusicStreamSnapshot GetStream() = 0;
};

// ==================== MusicEngine：本地播放状态机（纯逻辑，宿主可测） ====================
//
// 真机 MusicPlayer 与模拟器 MockMusicSource 共用本状态机——模式循环/暂停恢复/
// 让路语义只有一份实现（宿主断言见 ui/tests/test_framework.cc）。
// 本类无锁、无平台依赖；调用方负责串行化（真机 player 互斥 / 模拟器单线程）。
//
// 让路（yielded）语义：
// - SetYielded(true)：输出侧暂停（position 冻结），但 state 保持 kPlaying——
//   会话结束后 SetYielded(false) 自动恢复；
// - 让路期间用户手动 TogglePause → kPaused：让路结束后不再自动恢复（用户意图优先）。
//
// generation：任何"换曲/停止"类状态迁移自增——真机解码任务以它检测
// "当前打开的文件已失效，需要重开"（暂停/让路不增代，同一文件续播）。
class MusicEngine {
public:
    // ===== 列表 =====
    // 重扫同步：尽量按路径保持正在播放的曲目（找不到 → 停止）；选中位钳位。
    void SetTracks(std::vector<std::string> tracks);
    const std::vector<std::string>& tracks() const { return tracks_; }
    size_t track_count() const { return tracks_.size(); }
    // 删除一条：调整播放/选中下标；删的是正在播放曲目 → 停止。返回是否删除成功。
    bool RemoveTrackAt(size_t index);

    // ===== 选中位（列表光标，环绕） =====
    int selected() const { return selected_; }
    void MoveSelection(int delta);   // 空列表 no-op；结果环绕钳位
    void SelectAt(int index);

    // ===== 播放控制 =====
    bool PlayAt(int index);          // 越界返回 false；→ kPlaying、position=0、选中位同步
    void TogglePause();              // kPlaying ↔ kPaused；kStopped 无操作
    void Stop();                     // → kStopped（playing_index/position 清零）
    void NextManual();               // 手动下一曲：回绕并播放；kStopped = 播放选中曲
    void OnTrackEnded();             // 曲终自动决策（按 mode，见 ResolveTrackEnd）

    // ===== 让路（对话/推流会话） =====
    void SetYielded(bool yielded);
    bool yielded() const { return yielded_; }

    // ===== 走时 =====
    void Tick(uint32_t delta_ms);              // 仅 kPlaying 且未让路时推进 position
    void SetTrackDuration(uint32_t ms);        // 当前曲目时长（0=未知；换曲自动清零）
    uint32_t position_ms() const { return position_ms_; }
    uint32_t duration_ms() const { return duration_ms_; }

    // ===== 模式 =====
    MusicPlayMode mode() const { return mode_; }
    void SetMode(MusicPlayMode mode) { mode_ = mode; }
    MusicPlayMode CycleMode();                 // once→next→loop→once，返回新模式

    // ===== 快照/观测 =====
    LocalMusicState state() const { return state_; }
    int playing_index() const { return playing_index_; }
    uint32_t generation() const { return generation_; }
    // 正在播放/暂停的曲目路径；kStopped 或越界返回 nullptr
    const std::string* current_track() const;
    LocalMusicSnapshot GetSnapshot() const;

private:
    std::vector<std::string> tracks_;
    int selected_ = 0;
    LocalMusicState state_ = LocalMusicState::kStopped;
    MusicPlayMode mode_ = MusicPlayMode::kLoop;  // 缺省列表循环（页面从 NVS 恢复）
    int playing_index_ = -1;
    uint32_t position_ms_ = 0;
    uint32_t duration_ms_ = 0;
    bool yielded_ = false;
    uint32_t generation_ = 0;
};

// ==================== MusicModel：文案/格式化纯函数（宿主可测） ====================
class MusicModel {
public:
    // 模式持久化（设备 NVS / 模拟器 MockSettings 同一 ns/key；页面与串口共用）
    static constexpr const char* kSettingsNs = "music";   // <=15 字符（NVS 限制）
    static constexpr const char* kModeKey = "mode";
    static constexpr MusicPlayMode kDefaultMode = MusicPlayMode::kLoop;

    // 模式循环：once → next → loop → once
    static MusicPlayMode NextMode(MusicPlayMode mode);
    // 模式短文案（状态行/串口回显）："单曲" / "顺序" / "循环"
    static const char* ModeText(MusicPlayMode mode);
    // 模式 key（NVS 值/串口参数）："once" / "next" / "loop"；ParseModeKey 反解
    static const char* ModeKey(MusicPlayMode mode);
    static bool ParseModeKey(const std::string& key, MusicPlayMode* out);

    // 曲终自动决策（MusicEngine::OnTrackEnded 同一实现，直接暴露供断言）：
    // 返回下一曲下标；-1 = 停止（once 恒停；next 末尾停；loop 回绕；空列表停）。
    static int ResolveTrackEnd(MusicPlayMode mode, int index, int count);
    // 手动下一曲下标（恒回绕；空列表返回 -1）
    static int ManualNextIndex(int index, int count);

    // 歌词三行拆分（legacy SetMusicLyric 同款算法，行为零回归）：
    // "上一句\n当前句\n下一句"；单行文本（错误提示等）只落 cur；无 \n\n 尾段可为空。
    static void SplitLyric(const std::string& raw, std::string* prev,
                           std::string* cur, std::string* next);

    // 进度文本（legacy SetMusicProgress 同款语义）：
    // dur>0 → "MM:SS / MM:SS"（pos 钳到 dur）；dur==0 → "MM:SS"；分钟 >99 自然扩位。
    static std::string FormatPosition(uint32_t position_ms, uint32_t duration_ms);
    // 进度千分比 [0,1000]；dur<=0 返回 0（进度条不动，legacy 同款），越界钳位
    static int ProgressPermille(uint32_t position_ms, uint32_t duration_ms);

    // 路径 → 展示名：取文件名并去扩展名（.mp3/.wav 大小写不敏感；无扩展名原样）
    static std::string DisplayName(const std::string& path);

    // 本地状态行文案：播放中 / 已暂停 / 让路中（"会话中 · 自动暂停"）/ 已停止
    static const char* StateText(const LocalMusicSnapshot& snap);
    // 空态主文案：无卡 = "未插入 SD 卡"；有卡无歌 = "music 目录暂无歌曲"
    static const char* EmptyTitle(bool sd_ready);
    // 空态引导行（两行）：拷贝路径提示 + AI 推流提示（推流不需要 SD 卡）
    static const char* EmptyHintLine1(bool sd_ready);
    static const char* EmptyHintLine2();
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MUSIC_MODEL_H
