#ifndef AUDIO_PROCESSOR_H
#define AUDIO_PROCESSOR_H

#include <string>
#include <vector>
#include <functional>

#include <model_path.h>
#include "audio_codec.h"
#include "psram_allocator.h"  // 工单 26：处理器输出 PCM 走 PSRAM

class AudioProcessor {
public:
    virtual ~AudioProcessor() = default;
    
    virtual void Initialize(AudioCodec* codec, int frame_duration_ms, srmodel_list_t* models_list) = 0;
    virtual void Feed(std::vector<int16_t>&& data) = 0;
    virtual void Start() = 0;
    virtual void Stop() = 0;
    // 工单 72：会话结束后释放 AFE 与后台任务以回收内部 SRAM；默认空实现，
    // 需可重入/幂等，下次会话由 AudioService 懒重建 Initialize()。
    virtual void Release() {}
    virtual bool IsRunning() = 0;
    virtual void OnOutput(std::function<void(PsramVector<int16_t>&& data)> callback) = 0;
    virtual void OnVadStateChange(std::function<void(bool speaking)> callback) = 0;
    virtual size_t GetFeedSize() = 0;
    virtual void EnableDeviceAec(bool enable) = 0;
};

#endif
