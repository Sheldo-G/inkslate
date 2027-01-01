// 诊断/验收入口域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执
// 文案/[MICMAP] 日志格式串/守卫阈值逐字节不变；仅全局指针改为访问器、任务主体
// 与内存纪律注释原样保留）。
#include "ui/host/control/diag_commands.h"

#include <esp_heap_caps.h>  // heapstat（工单 25：内部 SRAM 水位观测）
#include <esp_wifi.h>       // heapstat rssi 字段（工单 33：环境相关性取证）
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/gpio.h>  // [MICMAP]：PA 强制关断（区分电回环/声学拾音）

#include <cmath>  // [MICMAP]：dBFS 计算
#include <cstdio>
#include <cstdlib>  // std::malloc（heapstat 任务表枚举，工单 25）
#include <cstring>
#include <memory>  // [MICMAP] 参数所有权
#include <string>
#include <vector>  // [MICMAP] 播放块

#include "application.h"  // voicetrig/qstat（工单 26：会话远程触发与队列归因）
#include "board.h"  // [MICMAP]：Board::GetAudioCodec
#include "codecs/box_audio_codec.h"  // [MICMAP]：ES7210 4-slot 原始采集
#include "ui/framework/key_event.h"  // rlcd_ui::Key（远程按键注入）
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/micmap_policy.h"  // 工单 29：micmap 内存守卫/堆核算纯判定段（宿主同源可测）
#include "ui/host/ui_host.h"  // PostRawKey（key 远程按键注入）

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// 工单 25：heapstat —— 内部 SRAM 水位 + 全部任务栈历史高水位（bytes）。
// 水位量纲 = MALLOC_CAP_INTERNAL（工单 19/23 的 20KB 安全线同口径）。
// 任务表用 uxTaskGetSystemState 全量枚举：不能用 xTaskGetHandle 按名查——
// 名字 ≥ configMAX_TASK_NAME_LEN(16) 会触发断言 abort（历史数据更新任务名曾达
// 17 字符，s1_boot_verify.log 实机踩中：assert tasks.c:2864 → RTC_SW_CPU_RST
// 重启；工单 14 起该任务已改短名 "ui_data_update"）。
// 栈余量 = 历史最小剩余（stack_free），任务栈瘦身的实测决策依据：
// 余量长期 >25% 才可下调，下调后复测本命令确认。
std::string HandleHeapStat() {
    char buf[160];
    // 工单 33：追加 rssi（当前 STA 关联 AP 信号；未连接=0）——平台期水位与
    // 无线环境相关性的取证字段（t37 弱信号日 ENV 分类的同源数据，被动常设）。
    int rssi = 0;
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        rssi = ap_info.rssi;
    }
    std::snprintf(buf, sizeof(buf),
                  "internal free=%u min=%u largest=%u | psram free=%u | rssi=%d",
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                  rssi);
    std::string out = buf;
    const UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t* tasks =
        static_cast<TaskStatus_t*>(std::malloc(sizeof(TaskStatus_t) * cap));
    if (tasks != nullptr) {
        const UBaseType_t n = uxTaskGetSystemState(tasks, cap, nullptr);
        for (UBaseType_t i = 0; i < n; ++i) {
            std::snprintf(buf, sizeof(buf), " | %s:%u",
                          (tasks[i].pcTaskName != nullptr) ? tasks[i].pcTaskName : "?",
                          static_cast<unsigned>(tasks[i].usStackHighWaterMark));
            out += buf;
        }
        std::free(tasks);
    }
    return out;
}

// 工单 33：heapdump —— 内部堆空闲块直方图（碎片化取证）。
// 摘要行（回执）：total_free/free_blocks/largest/alloc_blocks——free_blocks 数
// 与 largest 的组合区分"总量不足"与"碎片化"两种洼地成因；明细经
// heap_caps_print_heap_info 直接 printf 到控制台（逐区域+逐空闲块，输出较长，
// 抓取脚本需留足窗口）。治理前后对照 largest/free_blocks 演化。
std::string HandleHeapDump() {
    multi_heap_info_t info;
    heap_caps_get_info(&info, MALLOC_CAP_INTERNAL);
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "internal heap: total_free=%u free_blocks=%u largest=%u min_ever=%u "
                  "alloc_blocks=%u alloc_total=%u",
                  static_cast<unsigned>(info.total_free_bytes),
                  static_cast<unsigned>(info.free_blocks),
                  static_cast<unsigned>(info.largest_free_block),
                  static_cast<unsigned>(info.minimum_free_bytes),
                  static_cast<unsigned>(info.allocated_blocks),
                  static_cast<unsigned>(info.total_allocated_bytes));
    heap_caps_print_heap_info(MALLOC_CAP_INTERNAL);
    return buf;
}

// 远程按键注入（工单 05 真机验收脚本用）：与 iot_button 回调走**同一条**
// host::PostRawKey 链路（同源状态机 → 语义事件 → 页面），仅省去 GPIO 去抖。
// 长按时序由发送侧控制（down 与 up 的间隔 = 按住时长）。
std::string HandleKeyInject(const std::string& arg) {
    const size_t space = arg.find(' ');
    if (space == std::string::npos) {
        return "用法: key <boot|user> <down|up>";
    }
    const std::string key_name = arg.substr(0, space);
    const std::string action = arg.substr(space + 1);
    rlcd_ui::Key key;
    if (key_name == "boot") {
        key = rlcd_ui::Key::kBoot;
    } else if (key_name == "user" || key_name == "key") {
        key = rlcd_ui::Key::kUser;
    } else {
        return "未知按键：'" + key_name + "'（boot|user）";
    }
    bool pressed;
    if (action == "down") {
        pressed = true;
    } else if (action == "up") {
        pressed = false;
    } else {
        return "未知动作：'" + action + "'（down|up）";
    }
    rlcd_ui::host::PostRawKey(key, pressed);
    return std::string("已注入按键原始事件: ") + key_name + " " + action;
}

// 语音会话远程触发（工单 26 验收工具）：idle 态走 Application::WakeWordInvoke——
// 与唤醒词检测完全同路径（开音频通道 + 上传唤醒词环形缓存 + listen/detect 文本），
// 服务器随即回 TTS，speaking 态可全程远程验证（无需真人对麦克风说话）。
// 会话中不可重复触发（状态机语义保持与真实唤醒一致）。
std::string HandleVoiceTrig(const std::string& text) {
    auto& app = Application::GetInstance();
    const std::string word = text.empty() ? "你好小智" : text;
    const DeviceState state = app.GetDeviceState();
    if (state == kDeviceStateIdle) {
        app.WakeWordInvoke(word);
        return "voicetrig: idle → WakeWordInvoke(\"" + word + "\")，等待 connecting→listening→tts";
    }
    return "voicetrig: 非 idle 状态不可触发（state=" + std::to_string(static_cast<int>(state)) + "）";
}

// 音频队列快照（工单 26 归因）：设备状态 + 五队列深度/累计 + payload 字节数。
// 深度上限: decode/send=40（2400ms/60ms），encode/playback=2，testing=166。
std::string HandleQStat() {
    auto& app = Application::GetInstance();
    auto& audio = app.GetAudioService();
    const AudioQueuePressureStats s = audio.GetQueuePressureStats();
    const size_t bytes = audio.GetQueuePayloadBytes();
    char buf[224];
    std::snprintf(buf, sizeof(buf),
                  "state=%d dec=%u send=%u enc=%u play=%u bytes=%u push=%lu drop=%lu",
                  static_cast<int>(app.GetDeviceState()),
                  static_cast<unsigned>(s.decode_queue_size),
                  static_cast<unsigned>(s.send_queue_size),
                  static_cast<unsigned>(s.encode_queue_size),
                  static_cast<unsigned>(s.playback_queue_size),
                  static_cast<unsigned>(bytes),
                  static_cast<unsigned long>(s.decode_push_total),
                  static_cast<unsigned long>(s.decode_drop_total));
    return buf;
}

// 工单 27 验收基建（常设，与 voicetrig/qstat 同类）：ES7210 4-slot 原始电平测绘。
// 背景：AEC 全模式失效（26 §6）。ES7210 TDM 硬件槽序为 ADC1,ADC3,ADC2,ADC4
// （espressif esp-audio-dev es7210.c order_info 注释："TDM frames group the odd
// channels ahead of the even ones"）。已实测定案（evidence/t27/micmap-*）：
// slot0=MIC1(麦)、slot1=MIC3(ES8311 DAC 回环，PA 前取样——PA 强制关仍有信号)、
// slot2=MIC2(第二麦)、slot3=MIC4(悬空)——现网 ch0|ch1 掩码 [mic,ref] 映射正确；
// 真正根因是 MIC3 PGA 被驱动复位为 0dB（见 box_audio_codec.cc EnableInput 注释）。
// 模式 0=播 1kHz 正弦+PA 开；1=播正弦+PA 强制关（NS4150B CTRL=GPIO46 拉低）；2=静默本底。
// 每 ~240ms 输出一行各 slot RMS/峰值，结束打 SUMMARY（dBFS×10 = 20*log10(rms/32768)*10）。
struct MicMapParams {
    int mode;      // 0=正弦+PA开 1=正弦+PA关 2=静默
    int seconds;   // 采集时长（1-10）
    int volume;    // 播放音量（1-100，不写 NVS）
};

// 工单 29：任务主体与 FreeRTOS 退出解耦。vTaskDelete(nullptr) 永不返回，C++
// 析构永不执行——旧实现每次运行就此泄漏 out_chunk(~960B)+params(12B) 内部内存
// （r6b 现场 −9.6KB 滞留的组成部分之一，另见 micmap_policy.h 的 TX DMA 根因）。
// MicMapRun 是普通函数：全部缓冲走 RAII 出作用域，任何异常分支"不漏不重"。
void MicMapRun(const MicMapParams& params) {
    auto& app = Application::GetInstance();
    auto& audio = app.GetAudioService();
    auto* codec = Board::GetInstance().GetAudioCodec();
    auto* box = static_cast<BoxAudioCodec*>(codec);
    constexpr gpio_num_t kPaPin = GPIO_NUM_46;  // = AUDIO_CODEC_PA_PIN（config.h）
    constexpr int kFrames = 480;                // 20ms @24kHz
    constexpr int kSlots = 4;

    // 工单 29 守卫（micmap_policy.h，宿主断言同源）：r6 现场（webcfg 残留，
    // internal free=30515）直接进入 4-slot 重配，TX STD 通道 DMA 重分配失败 →
    // esp_codec_dev audio_codec_data_i2s.c set_drv_fs 对 reconfig 失败分支执行
    // `*(int*)0=0`（组件内故意写空，管理组件不可在本仓修）→ Core0
    // StoreProhibited panic。唯一防线 = 执行前采样，余量不足即拒绝（工单 27 建议①）。
    const int64_t free_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const int64_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const micmap::Preflight pre = micmap::MicMapPreflight(free_before, largest);
    if (!pre.allowed) {
        ESP_LOGE(TAG, "[MICMAP] rejected by preflight (%s): internal free=%ld largest=%ld "
                      "(need free>=%ld and largest>=%ld)",
                 pre.reason, (long)free_before, (long)largest,
                 (long)micmap::kMinInternalFreeBytes, (long)micmap::kMinLargestBlockBytes);
        return;
    }

    // 采集缓冲仅任务期存在（PSRAM 优先）：i2s_channel_read 是 CPU 拷贝，PSRAM 目标合法；
    // 静态数组会常驻 .bss 拉低 internal minimal（t26 红线 ≥15360），故动态申请。
    // RAII（工单 29）：唯一释放点 = 出作用域，全部提前 return 分支自动归还，不漏不重。
    struct CaptureBufFree {
        void operator()(int16_t* p) const { heap_caps_free(p); }
    };
    std::unique_ptr<int16_t[], CaptureBufFree> capture_buf(static_cast<int16_t*>(
        heap_caps_malloc(kFrames * kSlots * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    if (capture_buf == nullptr) {
        ESP_LOGE(TAG, "[MICMAP] capture buffer alloc failed");
        return;
    }
    const int saved_volume = codec->output_volume();

    ESP_LOGI(TAG, "[MICMAP] start mode=%d seconds=%d volume=%d",
             params.mode, params.seconds, params.volume);

    // 1) 停全部输入消费者，独占 I2S RX
    audio.EnableWakeWordDetection(false);
    audio.EnableVoiceProcessing(false);
    audio.EnableAudioTesting(false);
    codec->EnableInput(false);
    codec->EnableOutput(false);
    vTaskDelay(pdMS_TO_TICKS(1200));  // 等省电定时器见"双关"自停，避免中途关输入

    // 2) 4-slot 全掩码重开输入；再开输出（与 AudioCodec::Start 同序，避免 TDM 位宽重协商异常）。
    // 失败不再提前 return（工单 29）：diag_opened=false 跳过采集，仍走完整统一复原——
    // 失败可能发生在 set_fmt 之后（如 es7210 I2C 错），此时 TX 已被带到 32bit 态，必须复原。
    const bool diag_opened = box->DiagOpenInputAllSlots();
    if (!diag_opened) {
        ESP_LOGE(TAG, "[MICMAP] diag input open failed; capture skipped, restoring");
    } else if (params.mode != 2) {
        codec->EnableOutput(true);
        box->DiagSetOutputVolume(params.volume);
        if (params.mode == 1) {
            gpio_set_level(kPaPin, 0);  // 强制关 PA：只剩电回环，声学路径静默
        }
    }

    // 3) 采集循环：正弦 1kHz（24 样本周期，相位连续）与 20ms 读交替
    int16_t sine[kFrames];
    constexpr int16_t kAmp = 20000;  // ≈ -4.3dBFS
    for (int i = 0; i < kFrames; ++i) {
        sine[i] = static_cast<int16_t>(kAmp * std::sin(2 * M_PI * (i % 24) / 24.0));
    }
    std::vector<int16_t> out_chunk(sine, sine + kFrames);

    int64_t sumsq[kSlots] = {0};
    int16_t peak[kSlots] = {0};
    int64_t total_sumsq[kSlots] = {0};
    int16_t total_peak[kSlots] = {0};
    uint32_t total_frames = 0;
    const uint32_t windows = static_cast<uint32_t>(params.seconds) * 1000 / 20;
    for (uint32_t w = 0; diag_opened && w < windows; ++w) {
        if (params.mode != 2) {
            codec->OutputData(out_chunk);
            if (params.mode == 1) {
                gpio_set_level(kPaPin, 0);  // es8311 驱动可能周期性重开 PA，持续压制
            }
        }
        if (box->DiagReadRaw(capture_buf.get(), kFrames * kSlots) == 0) {
            ESP_LOGE(TAG, "[MICMAP] read failed at window %u", (unsigned)w);
            break;
        }
        for (int f = 0; f < kFrames; ++f) {
            for (int s = 0; s < kSlots; ++s) {
                const int16_t v = capture_buf[f * kSlots + s];
                sumsq[s] += static_cast<int64_t>(v) * v;
                total_sumsq[s] += static_cast<int64_t>(v) * v;
                const int16_t a = v < 0 ? static_cast<int16_t>(-v) : v;
                if (a > peak[s]) peak[s] = a;
                if (a > total_peak[s]) total_peak[s] = a;
            }
        }
        total_frames++;
        if ((w % 12) == 11) {  // 每 240ms 一行
            int32_t rms[kSlots];
            for (int s = 0; s < kSlots; ++s) {
                rms[s] = static_cast<int32_t>(
                    std::llround(std::sqrt(sumsq[s] / static_cast<double>(kFrames * 12))));
                sumsq[s] = 0;
            }
            ESP_LOGI(TAG, "[MICMAP] t=%ums s0 rms=%ld pk=%d s1 rms=%ld pk=%d "
                          "s2 rms=%ld pk=%d s3 rms=%ld pk=%d",
                     (unsigned)((w + 1) * 20), (long)rms[0], peak[0], (long)rms[1], peak[1],
                     (long)rms[2], peak[2], (long)rms[3], peak[3]);
            for (int s = 0; s < kSlots; ++s) peak[s] = 0;
        }
    }

    // 4) 汇总（dBFS×10）；diag 开链失败时跳过（total_frames=0 无意义）
    if (diag_opened) {
        int32_t db[kSlots];
        int32_t rms_total[kSlots];
        for (int s = 0; s < kSlots; ++s) {
            rms_total[s] =
                total_frames > 0
                    ? static_cast<int32_t>(std::llround(std::sqrt(
                          total_sumsq[s] / static_cast<double>(total_frames * kFrames))))
                    : 0;
            db[s] = rms_total[s] > 0
                ? static_cast<int32_t>(std::lround(200.0 * std::log10(rms_total[s] / 32768.0)))
                : -999;
        }
        ESP_LOGI(TAG, "[MICMAP] SUMMARY mode=%d vol=%d frames=%lu | "
                      "s0 rms=%ld pk=%d db=%ld.%ld | s1 rms=%ld pk=%d db=%ld.%ld | "
                      "s2 rms=%ld pk=%d db=%ld.%ld | s3 rms=%ld pk=%d db=%ld.%ld",
                 params.mode, params.volume, (unsigned long)total_frames,
                 (long)rms_total[0], total_peak[0], (long)(db[0] / 10),
                 (long)(std::abs(db[0]) % 10), (long)rms_total[1], total_peak[1],
                 (long)(db[1] / 10), (long)(std::abs(db[1]) % 10),
                 (long)rms_total[2], total_peak[2], (long)(db[2] / 10),
                 (long)(std::abs(db[2]) % 10), (long)rms_total[3], total_peak[3],
                 (long)(db[3] / 10), (long)(std::abs(db[3]) % 10));
    }

    // 5) 统一复原路径（正常完成 / diag_opened 失败共用单一出口，工单 29）：
    //    关诊断输出（es8311 close 自动拉低 PA）→ 关诊断输入 → 恢复唤醒词 →
    //    等 feed 任务经生产路径（ReadAudioData，含省电定时器重启）重开输入 →
    //    回放 boot 问候同款输出 open/close 序列 → 堆核算。
    //    根因（r6b，evidence/t14）：4-slot 重配把共享 TX STD 通道带到 32bit/立体声
    //    （DMA 链 6×1920B，生产 idle 稳态为 16bit/mono 6×512B），旧复原只关输入，
    //    TX 滞留该态（internal free 46087→36459）且 data-if 簿记与驱动态失配；
    //    下次会话开启时 TX 重配触发 1920→512B DMA free/realloc 高峰 → tlsf_free
    //    双重释放断言复位。输出 open（input 运行中）是每次会话都在走的生产转移，
    //    可把 TX 收敛回生产配置并归还 DMA 链；随后 close 走 "Pending out channel"
    //    路径（TX 保持 enabled）= 生产 idle 稳态。
    if (diag_opened && params.mode != 2) {
        box->DiagSetOutputVolume(saved_volume);
        codec->EnableOutput(false);
    }
    box->DiagCloseInput();  // 自判 input_enabled_，失败分支下为无害 no-op
    audio.EnableWakeWordDetection(true);
    for (int i = 0; i < 60 && !codec->input_enabled(); ++i) {
        vTaskDelay(pdMS_TO_TICKS(50));  // 等生产路径重开输入（实测 <100ms）
    }
    if (!codec->input_enabled()) {
        ESP_LOGW(TAG, "[MICMAP] input not reopened within 3s; restore output cycle anyway");
    }
    codec->EnableOutput(true);   // TX STD 32bit/stereo → 16bit/mono，DMA 链归还
    codec->EnableOutput(false);  // idle 关断 → pending，TX 保持 enabled = 生产稳态
    vTaskDelay(pdMS_TO_TICKS(300));  // 等 feed 任务跑几轮再采样，核算稳态值

    // 堆核算（工单 27 建议③）：internal free 应回到执行前水平；残留超阈值 =
    // DMA 链未完整归还，显式告警提示重启后再开语音会话。后台瞬态（天气 TLS/
    // MQTT 缓冲，实测可达 −12KB，verify_a run7）会造成首采误报——超标时延时
    // 复采一次取较宽裕值：瞬态 1.5s 内过境，DMA 滞留不会恢复。
    const int64_t free_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    int64_t free_settled = free_after;
    if (micmap::MicMapHeapResidualExceeded(free_before, free_after)) {
        vTaskDelay(pdMS_TO_TICKS(1500));
        const int64_t resample = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        if (resample > free_settled) free_settled = resample;
    }
    if (micmap::MicMapHeapResidualExceeded(free_before, free_settled)) {
        ESP_LOGW(TAG, "[MICMAP] WARN heap residual: before=%ld after=%ld settled=%ld — "
                      "DMA 链未完整归还，建议重启设备后再开语音会话（工单 29 核算）",
                 (long)free_before, (long)free_after, (long)free_settled);
    } else {
        ESP_LOGI(TAG, "[MICMAP] heap restored: before=%ld after=%ld",
                 (long)free_before, (long)free_settled);
    }
    ESP_LOGI(TAG, "[MICMAP] done, wake word restored");
}

void MicMapTask(void* arg) {
    std::unique_ptr<MicMapParams> params(static_cast<MicMapParams*>(arg));
    MicMapRun(*params);
    params.reset();  // vTaskDelete 不返回、析构不执行——显式释放（工单 29）
    vTaskDelete(nullptr);
}

std::string HandleMicMap(const std::string& arg) {
    auto& app = Application::GetInstance();
    if (app.GetDeviceState() != kDeviceStateIdle) {
        return "micmap: 仅 idle 态可用（state=" +
               std::to_string(static_cast<int>(app.GetDeviceState())) + "）";
    }
    int mode = 0, seconds = 3, volume = 70;
    if (!arg.empty() && std::sscanf(arg.c_str(), "%d %d %d", &mode, &seconds, &volume) < 1) {
        return "micmap: 参数解析失败。用法: micmap [mode:0=正弦PA开|1=正弦PA关|2=静默] [秒1-10] [音量1-100]";
    }
    if (mode < 0 || mode > 2) return "micmap: mode 须为 0/1/2";
    if (seconds < 1 || seconds > 10) return "micmap: 秒数须为 1-10";
    if (volume < 1 || volume > 100) return "micmap: 音量须为 1-100";
    // 工单 29 守卫（同步实测，串口即时返回拒绝原因；MicMapRun 入口再核一次）：
    // r6 现场复现 = webcfg selftest 残留态 free 30515 → 当年直接进 4-slot 重配
    // → DMA 分配失败 → esp_codec_dev 故意写空 panic；现在提前拒绝、不触音频链。
    const int64_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const int64_t largest_now = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const micmap::Preflight pre = micmap::MicMapPreflight(free_now, largest_now);
    if (!pre.allowed) {
        char buf[224];
        std::snprintf(buf, sizeof(buf),
                      "micmap: 拒绝执行——内部内存不足（%s: free=%ld largest=%ld，"
                      "需 free>=%ld 且最大块>=%ld）；先释放内存（如 webcfg off）再试（工单 29 守卫）",
                      pre.reason, (long)free_now, (long)largest_now,
                      (long)micmap::kMinInternalFreeBytes, (long)micmap::kMinLargestBlockBytes);
        return buf;
    }
    auto* p = new MicMapParams{mode, seconds, volume};
    if (xTaskCreate(MicMapTask, "micmap", 4096, p, 5, nullptr) != pdPASS) {
        delete p;
        return "micmap: 任务创建失败";
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "micmap: mode=%d %ds vol=%d 已启动，日志前缀 [MICMAP]", mode, seconds, volume);
    return buf;
}

// 工单 27 验收工具：运行期改 ES7210 MIC3（回环参考）PGA 增益，做同固件 A/B 归因——
// `refgain 0` = 复现缺陷基线（es7210_start 复位后的原始状态，参考 -43dBFS），
// `refgain 30` = 修复态（EnableInput 生产值）。下次输入重开（省电/会话）时被
// EnableInput 覆盖回生产值，故 A/B 测试需紧接着 voicetrig。
std::string HandleRefGain(const std::string& arg) {
    float db = 30.0f;
    if (!arg.empty()) {
        char* end = nullptr;
        db = std::strtof(arg.c_str(), &end);
        if (end == arg.c_str() || db < 0.0f || db > 37.5f) {
            return "refgain: 须为 0-37.5 的 dB 值（0=缺陷基线，30=修复态）";
        }
    }
    auto* box = static_cast<BoxAudioCodec*>(Board::GetInstance().GetAudioCodec());
    box->DiagSetRefGain(db);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "refgain: MIC3 参考增益 → %.1f dB（重开输入后恢复生产值）", (double)db);
    return buf;
}

// 工单 71：TTS 尾回声掩蔽窗运行期查询/调参（A/B 实测：echomask 0=关，默认 600ms，上限 2000ms）
std::string HandleEchoMask(const std::string& arg) {
    auto& app = Application::GetInstance();
    const uint32_t prev = app.GetEchoTailMaskMs();
    if (arg.empty()) {
        char buf[112];
        std::snprintf(buf, sizeof(buf), "echomask: %u ms (total_dropped=%u)",
                      static_cast<unsigned>(prev),
                      static_cast<unsigned>(app.GetEchoTailDroppedCount()));
        return buf;
    }
    char* end = nullptr;
    const long val = std::strtol(arg.c_str(), &end, 10);
    if (end == arg.c_str() || *end != '\0' || val < 0 || val > 2000) {
        return "echomask: 须为 0-2000 的整数毫秒（0=关闭，默认 600）";
    }
    app.SetEchoTailMaskMs(static_cast<uint32_t>(val));
    char buf[112];
    std::snprintf(buf, sizeof(buf), "echomask: %u -> %ld ms (total_dropped=%u)",
                  static_cast<unsigned>(prev), val,
                  static_cast<unsigned>(app.GetEchoTailDroppedCount()));
    return buf;
}

// 串口适配层（注册表 handler 签名）
std::string CmdVoiceTrig(const std::string& text) {
    return HandleVoiceTrig(text);
}

std::string CmdQStat(const std::string& arg) {
    (void)arg;
    return HandleQStat();
}

std::string CmdHeapStat(const std::string& arg) {
    (void)arg;
    return HandleHeapStat();
}

std::string CmdHeapDump(const std::string& arg) {
    (void)arg;
    return HandleHeapDump();
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* DiagHelpFragment() {
    return " | key <boot|user> <down|up>（远程按键注入，验收脚本用）"
           " | voicetrig [文本]（远程触发语音会话/TTS，工单 26）"
           " | qstat（音频队列快照，工单 26）"
           " | micmap [mode:0=正弦PA开|1=正弦PA关|2=静默] [秒] [音量]"
           "（ES7210 4-slot 电平测绘，工单 27；内部内存<36KB拒绝执行，工单 29）"
           " | refgain [db:0-37.5]（MIC3 回环参考 PGA 运行期 A/B，工单 27）"
           " | echomask [ms:0-2000]（TTS 尾回声掩蔽窗，0=关/默认600，工单 71）"
           " | heapstat（内部SRAM水位+任务栈高水位+rssi，工单 25/33）"
           " | heapdump（内部堆空闲块直方图，碎片化取证，工单 33）";
}

}  // namespace

void RegisterDiagCommands() {
    RegisterCommand("key", HandleKeyInject, false);
    RegisterCommand("voicetrig", CmdVoiceTrig, true);  // 唤醒词文本保留原始大小写
    RegisterCommand("qstat", CmdQStat, false);         // 工单 26：音频队列归因快照
    RegisterCommand("micmap", HandleMicMap, false);    // 工单 27：ES7210 4-slot 电平测绘
    RegisterCommand("refgain", HandleRefGain, false);  // 工单 27：参考通道 PGA 运行期 A/B
    RegisterCommand("echomask", HandleEchoMask, false);  // 工单 71：TTS 尾回声掩蔽窗
    RegisterCommand("heapstat", CmdHeapStat, false);   // 工单 25：内部 SRAM 水位 + 任务栈高水位
    RegisterCommand("heapdump", CmdHeapDump, false);   // 工单 33：内部堆空闲块直方图
    RegisterHelpFragment(DiagHelpFragment());
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
