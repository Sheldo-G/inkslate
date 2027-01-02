#include "afe_audio_processor.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>  // 工单 33：xTaskCreateWithCaps（PSRAM 任务栈）

#define PROCESSOR_RUNNING (1 << 0)
#define PROCESSOR_EXIT    (1 << 1)
#define PROCESSOR_EXITED  (1 << 2)

#define TAG "AfeAudioProcessor"

AfeAudioProcessor::AfeAudioProcessor()
    : afe_data_(nullptr) {
    event_group_ = xEventGroupCreate();
}

void AfeAudioProcessor::Initialize(AudioCodec* codec, int frame_duration_ms, srmodel_list_t* models_list) {
    // 工单 72：幂等懒重建——已就绪直接复用，残留半初始化态先清理。
    if (afe_data_ != nullptr && task_running_) {
        return;
    }
    if (afe_data_ != nullptr || task_running_) {
        Release();
    }

    codec_ = codec;
    frame_samples_ = frame_duration_ms * 16000 / 1000;
    is_speaking_ = false;

    // Pre-allocate output buffer capacity
    output_buffer_.clear();
    output_buffer_.reserve(frame_samples_);

    int ref_num = codec_->input_reference() ? 1 : 0;

    std::string input_format;
    for (int i = 0; i < codec_->input_channels() - ref_num; i++) {
        input_format.push_back('M');
    }
    for (int i = 0; i < ref_num; i++) {
        input_format.push_back('R');
    }

    srmodel_list_t *models;
    if (models_list == nullptr) {
        owned_models_ = esp_srmodel_init("model");
        models = owned_models_;
    } else {
        models = models_list;
    }

    char* ns_model_name = esp_srmodel_filter(models, ESP_NSNET_PREFIX, NULL);
    char* vad_model_name = esp_srmodel_filter(models, ESP_VADN_PREFIX, NULL);
    
    afe_config_t* afe_config = afe_config_init(input_format.c_str(), NULL, AFE_TYPE_VC, AFE_MODE_HIGH_PERF);
    // 工单 26：AEC 用 SR_HIGH_PERF（面向语音识别的高性能回声消除），不用 VOIP_HIGH_PERF。
    // 理由：本 AFE 的输出经 opus 上传云端 ASR（识别场景，非人耳通话场景），SR 系列正是
    // esp-sr 为识别链路设计的模式（esp_aec.h: "High Performance AEC for speech recognition"），
    // 唤醒词 AFE（afe_wake_word.cc）同款模式已在量产路径验证。内存差异决定性：esp-sr 官方
    // AEC 资源表 VOIP_HIGH_PERF 内部 RAM 69.2KB vs SR_HIGH_PERF 8.2KB——实测 VOIP_HIGH_PERF
    // 下本 AFE 创建瞬吃 ~24.8KB 内部 SRAM（free 44.7K→16B，audio_communication 任务栈 OOM
    // 静默创建失败→会话音频链路僵尸，FEED ring buffer full 洪流全程）。AEC 打断语义保留
    // （aec_init=true + EnableDeviceAec 路径不变）。
    afe_config->aec_mode = AEC_MODE_SR_HIGH_PERF;
    afe_config->vad_mode = VAD_MODE_0;
    afe_config->vad_min_noise_ms = 100;
    if (vad_model_name != nullptr) {
        afe_config->vad_model_name = vad_model_name;
    }

    if (ns_model_name != nullptr) {
        afe_config->ns_init = true;
        afe_config->ns_model_name = ns_model_name;
        afe_config->afe_ns_mode = AFE_NS_MODE_NET;
    } else {
        afe_config->ns_init = false;
    }

    afe_config->agc_init = false;
    afe_config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;

#ifdef CONFIG_USE_DEVICE_AEC
    afe_config->aec_init = true;
    afe_config->vad_init = false;
#else
    afe_config->aec_init = false;
    afe_config->vad_init = true;
#endif

    {
        std::lock_guard<std::mutex> lock(afe_mutex_);
        afe_iface_ = esp_afe_handle_from_config(afe_config);
        afe_data_ = (afe_iface_ != nullptr) ? afe_iface_->create_from_config(afe_config) : nullptr;
    }
    // 工单 72：create_from_config 已拷贝配置，必须立即释放 afe_config（含 mic_ids/ref_ids），
    // 防止多次会话 Initialize/Release 循环泄漏堆内存。
    afe_config_free(afe_config);

    if (afe_data_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create AFE data (internal free=%u largest=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        return;
    }

    ESP_LOGI(TAG, "AFE created: internal free=%u minimal=%u psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    xEventGroupClearBits(event_group_, PROCESSOR_RUNNING | PROCESSOR_EXIT | PROCESSOR_EXITED);

    // 工单 26/33/72：任务栈优先 PSRAM（WithCaps），失败回退内部栈；任务退出时按
    // task_ext_stack_ 配对调用 vTaskDeleteWithCaps(NULL) / vTaskDelete(NULL)，
    // 使 Release() 可干净回收任务栈与 AFE 内部缓冲，无泄漏、无堆损坏。
    auto comm_entry = [](void* arg) {
        auto* self = static_cast<AfeAudioProcessor*>(arg);
        const bool ext_stack = self->task_ext_stack_;
        self->AudioProcessorTask();
        xEventGroupSetBits(self->event_group_, PROCESSOR_EXITED);
        if (ext_stack) {
            vTaskDeleteWithCaps(NULL);
        } else {
            vTaskDelete(NULL);
        }
    };
    task_ext_stack_ = true;
    task_running_ = true;
    BaseType_t created = xTaskCreateWithCaps(
        comm_entry, "audio_communication", 4096, this, 3, NULL,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        task_ext_stack_ = false;
        created = xTaskCreate(comm_entry, "audio_communication", 4096, this, 3, NULL);
    }
    if (created != pdPASS) {
        task_running_ = false;
        ESP_LOGE(TAG, "Failed to create audio_communication task (internal free=%u), destroying AFE",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        std::lock_guard<std::mutex> lock(afe_mutex_);
        afe_iface_->destroy(afe_data_);
        afe_data_ = nullptr;
        afe_iface_ = nullptr;
        return;
    }
}

AfeAudioProcessor::~AfeAudioProcessor() {
    Release();
    vEventGroupDelete(event_group_);
}

void AfeAudioProcessor::Release() {
    if (!task_running_ && afe_data_ == nullptr && owned_models_ == nullptr) {
        return;
    }
    xEventGroupClearBits(event_group_, PROCESSOR_RUNNING);
    xEventGroupSetBits(event_group_, PROCESSOR_EXIT);
    if (task_running_) {
        EventBits_t exited = xEventGroupWaitBits(
            event_group_, PROCESSOR_EXITED, pdTRUE, pdTRUE, pdMS_TO_TICKS(500));
        if ((exited & PROCESSOR_EXITED) == 0) {
            ESP_LOGW(TAG, "Timed out waiting for audio_communication task exit");
        }
        task_running_ = false;
        // 给 FreeRTOS 空闲任务一个 tick 完成自删除任务 TCB/栈回收
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    {
        std::lock_guard<std::mutex> lock(afe_mutex_);
        if (afe_data_ != nullptr && afe_iface_ != nullptr) {
            afe_iface_->destroy(afe_data_);
        }
        afe_data_ = nullptr;
        afe_iface_ = nullptr;
        output_buffer_.clear();
        output_buffer_.shrink_to_fit();
        is_speaking_ = false;
        if (owned_models_ != nullptr) {
            esp_srmodel_deinit(owned_models_);
            owned_models_ = nullptr;
        }
    }
    xEventGroupClearBits(event_group_, PROCESSOR_EXIT | PROCESSOR_EXITED);
    ESP_LOGI(TAG, "AFE released: internal free=%u largest=%u psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

size_t AfeAudioProcessor::GetFeedSize() {
    std::lock_guard<std::mutex> lock(afe_mutex_);
    if (afe_data_ == nullptr || afe_iface_ == nullptr) {
        return 0;
    }
    return afe_iface_->get_feed_chunksize(afe_data_);
}

void AfeAudioProcessor::Feed(std::vector<int16_t>&& data) {
    std::lock_guard<std::mutex> lock(afe_mutex_);
    if (afe_data_ == nullptr || afe_iface_ == nullptr) {
        return;
    }
    afe_iface_->feed(afe_data_, data.data());
}

void AfeAudioProcessor::Start() {
    xEventGroupSetBits(event_group_, PROCESSOR_RUNNING);
}

void AfeAudioProcessor::Stop() {
    xEventGroupClearBits(event_group_, PROCESSOR_RUNNING);
    std::lock_guard<std::mutex> lock(afe_mutex_);
    if (afe_data_ != nullptr && afe_iface_ != nullptr) {
        afe_iface_->reset_buffer(afe_data_);
    }
}

bool AfeAudioProcessor::IsRunning() {
    return (xEventGroupGetBits(event_group_) & PROCESSOR_RUNNING) != 0;
}

void AfeAudioProcessor::OnOutput(std::function<void(PsramVector<int16_t>&& data)> callback) {
    output_callback_ = callback;
}

void AfeAudioProcessor::OnVadStateChange(std::function<void(bool speaking)> callback) {
    vad_state_change_callback_ = callback;
}

void AfeAudioProcessor::AudioProcessorTask() {
    auto fetch_size = afe_iface_->get_fetch_chunksize(afe_data_);
    auto feed_size = afe_iface_->get_feed_chunksize(afe_data_);
    ESP_LOGI(TAG, "Audio communication task started, feed size: %d fetch size: %d",
        feed_size, fetch_size);

    while (true) {
        EventBits_t bits = xEventGroupWaitBits(
            event_group_, PROCESSOR_RUNNING | PROCESSOR_EXIT,
            pdFALSE, pdFALSE, portMAX_DELAY);
        if (bits & PROCESSOR_EXIT) {
            break;
        }

        // 工单 72：有界等待 50ms，避免 Release() 发退出信号时永久卡死在 portMAX_DELAY。
        auto res = afe_iface_->fetch_with_delay(afe_data_, pdMS_TO_TICKS(50));
        EventBits_t after = xEventGroupGetBits(event_group_);
        if (after & PROCESSOR_EXIT) {
            break;
        }
        if ((after & PROCESSOR_RUNNING) == 0) {
            continue;
        }
        if (res == nullptr || res->ret_value == ESP_FAIL) {
            continue;
        }

        // VAD state change
        if (vad_state_change_callback_) {
            if (res->vad_state == VAD_SPEECH && !is_speaking_) {
                is_speaking_ = true;
                vad_state_change_callback_(true);
            } else if (res->vad_state == VAD_SILENCE && is_speaking_) {
                is_speaking_ = false;
                vad_state_change_callback_(false);
            }
        }

        if (output_callback_) {
            size_t samples = res->data_size / sizeof(int16_t);
            
            // Add data to buffer
            output_buffer_.insert(output_buffer_.end(), res->data, res->data + samples);
            
            // Output complete frames when buffer has enough data
            while (output_buffer_.size() >= frame_samples_) {
                if (output_buffer_.size() == frame_samples_) {
                    // If buffer size equals frame size, move the entire buffer
                    output_callback_(std::move(output_buffer_));
                    output_buffer_.clear();
                    output_buffer_.reserve(frame_samples_);
                } else {
                    // If buffer size exceeds frame size, copy one frame and remove it
                    output_callback_(PsramVector<int16_t>(output_buffer_.begin(), output_buffer_.begin() + frame_samples_));
                    output_buffer_.erase(output_buffer_.begin(), output_buffer_.begin() + frame_samples_);
                }
            }
        }
    }
}

void AfeAudioProcessor::EnableDeviceAec(bool enable) {
    std::lock_guard<std::mutex> lock(afe_mutex_);
    if (afe_data_ == nullptr || afe_iface_ == nullptr) {  // 工单 26/72：未建或已释放守卫
        ESP_LOGE(TAG, "AFE data is null, cannot toggle device AEC");
        return;
    }
    if (enable) {
#if CONFIG_USE_DEVICE_AEC
        afe_iface_->disable_vad(afe_data_);
        afe_iface_->enable_aec(afe_data_);
#else
        ESP_LOGE(TAG, "Device AEC is not supported");
#endif
    } else {
        afe_iface_->disable_aec(afe_data_);
        afe_iface_->enable_vad(afe_data_);
    }
}
