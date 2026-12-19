#ifndef RLCD_UI_FRAMEWORK_LOG_SINK_H
#define RLCD_UI_FRAMEWORK_LOG_SINK_H

#include <cstdarg>
#include <cstdio>

// 日志注入接口：框架与页面代码不得依赖 esp_log（硬件无关约束），
// 日志经此接口注入——真机绑定 ESP_LOGx（ui/host/device_services.cc），
// 模拟器绑定 printf/console，宿主测试绑定收集器（可断言日志行为）。
namespace rlcd_ui {

enum class LogLevel { kDebug, kInfo, kWarn, kError };

class LogSink {
public:
    virtual ~LogSink() = default;
    // 实现必须线程安全或约定仅 UI 线程调用（本项目约定：仅 UI 线程调用）。
    virtual void Write(LogLevel level, const char* tag, const char* message) = 0;
};

// printf 风格日志助手：格式化进栈缓冲后调 sink->Write；sink 为空时静默丢弃。
// 仅框架/宿主使用；页面代码一般不需要直接打日志。
inline void UiLogf(LogSink* sink, LogLevel level, const char* tag, const char* fmt, ...) {
    if (sink == nullptr) return;
    char buf[192];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    sink->Write(level, tag, buf);
}

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_LOG_SINK_H
