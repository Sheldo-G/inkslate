// SDL2 原生 Windows 窗口版模拟器（工单 03 副产物：开发迭代用，无浏览器依赖）。
//
// 与 WASM 版同一份 SimApp / 阈值管线 / 按键状态机；仅窗口与输入后端不同。
// 键位：→/B = BOOT，←/K = KEY，P = 导出 PNG（exe 同目录），Esc = 退出。
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

#include <SDL.h>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"

namespace {

rlcd_sim::SimApp g_app;

void ExportPng() {
    char path[260];
    std::time_t t = std::time(nullptr);
    struct tm tmv;
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::snprintf(path, sizeof(path), "rlcd-screen-%04d%02d%02d-%02d%02d%02d.png",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    if (rlcd_sim::WritePngFile(path, g_app.framebuffer(),
                               rlcd_sim::SimApp::kWidth, rlcd_sim::SimApp::kHeight)) {
        std::printf("PNG 已导出：%s\n", path);
    } else {
        std::printf("PNG 导出失败：%s\n", path);
    }
}

// wall ms → 按键映射（-1 = 不处理）
int KeyIdFromScancode(SDL_Scancode sc) {
    if (sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_B) return 0;  // BOOT
    if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_K) return 1;   // KEY
    return -1;
}

}  // namespace

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL_Init 失败：%s\n", SDL_GetError());
        return 1;
    }
    constexpr int kScale = 2;
    SDL_Window* window = SDL_CreateWindow(
        "RLCD Simulator (SDL2) — 400x300 1-bit",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        rlcd_sim::SimApp::kWidth * kScale, rlcd_sim::SimApp::kHeight * kScale, 0);
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24,
                                             SDL_TEXTUREACCESS_STREAMING,
                                             rlcd_sim::SimApp::kWidth,
                                             rlcd_sim::SimApp::kHeight);

    g_app.Init(SDL_GetTicks());

    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_KEYDOWN: {
                    if (ev.key.repeat) break;  // 长按由 C++ 状态机计时
                    if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { running = false; break; }
                    if (ev.key.keysym.scancode == SDL_SCANCODE_P) { ExportPng(); break; }
                    int id = KeyIdFromScancode(ev.key.keysym.scancode);
                    if (id >= 0) {
                        g_app.PressDown(id == 0 ? rlcd_ui::Key::kBoot : rlcd_ui::Key::kUser,
                                        SDL_GetTicks());
                    }
                    break;
                }
                case SDL_KEYUP: {
                    int id = KeyIdFromScancode(ev.key.keysym.scancode);
                    if (id >= 0) {
                        g_app.PressUp(id == 0 ? rlcd_ui::Key::kBoot : rlcd_ui::Key::kUser,
                                      SDL_GetTicks());
                    }
                    break;
                }
                // ---- 工单 63：鼠标 → 触摸注入（点击=tap / 水平拖拽=滑 /
                // 按住=长按 / 连点=双击；手势判定在同源 TouchGestureModel，
                // 本层只做 2× 缩放坐标折算，与 win32 版映射一致）----
                case SDL_MOUSEBUTTONDOWN: {
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        g_app.TouchSample(ev.button.x / kScale, ev.button.y / kScale,
                                          true, SDL_GetTicks());
                    }
                    break;
                }
                case SDL_MOUSEMOTION: {
                    if (ev.motion.state & SDL_BUTTON_LMASK) {
                        g_app.TouchSample(ev.motion.x / kScale, ev.motion.y / kScale,
                                          true, SDL_GetTicks());
                    }
                    break;
                }
                case SDL_MOUSEBUTTONUP: {
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        g_app.TouchSample(ev.button.x / kScale, ev.button.y / kScale,
                                          false, SDL_GetTicks());
                    }
                    break;
                }
                default:
                    break;
            }
        }

        g_app.Step(SDL_GetTicks());

        // 1-bit 帧缓冲（0/255 灰度 1B/px）→ RGB24（3B/px）texture → 2× 放大呈现
        static std::vector<uint8_t> rgb;
        constexpr int kW = rlcd_sim::SimApp::kWidth;
        constexpr int kH = rlcd_sim::SimApp::kHeight;
        rgb.resize(static_cast<size_t>(kW) * kH * 3);
        const uint8_t* fb = g_app.framebuffer();
        for (int i = 0; i < kW * kH; ++i) {
            uint8_t v = fb[i];
            rgb[static_cast<size_t>(i) * 3] = v;
            rgb[static_cast<size_t>(i) * 3 + 1] = v;
            rgb[static_cast<size_t>(i) * 3 + 2] = v;
        }
        SDL_UpdateTexture(texture, nullptr, rgb.data(), kW * 3);
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
        SDL_Delay(5);
    }

    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
