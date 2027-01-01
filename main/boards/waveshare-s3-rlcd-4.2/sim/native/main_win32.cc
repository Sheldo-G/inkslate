// Win32 GDI 原生窗口版模拟器（工单 03 副产物的零依赖兜底：无需 SDL2）。
//
// 与 WASM/SDL 版同一份 SimApp / 阈值管线 / 按键状态机；GDI StretchDIBits 2× 呈现。
// 键位：→/B = BOOT，←/K = KEY，P = 导出 PNG（exe 工作目录），Esc = 退出。
// 触摸（工单 63，鼠标映射）：左键点击 = tap（KEY 短按）、水平拖拽 = 滑动导航
//（左滑 BOOT/右滑 KEY）、按住 ≥550ms = 长按（词牌同源）、快速连点 = 双击。
// 构建：CMake 检测不到 third_party/SDL2-* 时自动选用本文件。
#include <windows.h>
#include <windowsx.h>  // GET_X_LPARAM/GET_Y_LPARAM（工单 63 触摸映射）

#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"

namespace {

constexpr int kScale = 2;
constexpr int kW = rlcd_sim::SimApp::kWidth;
constexpr int kH = rlcd_sim::SimApp::kHeight;

rlcd_sim::SimApp g_app;
bool g_boot_held = false;
bool g_user_held = false;
bool g_touch_down = false;  // 工单 63：鼠标左键触摸跟踪态

// 8bpp 灰度 DIB 信息头（256 项调色板，恒等灰阶）；行自底向上
std::vector<uint8_t> g_dib;  // BITMAPINFO + 像素数据（拷贝自帧缓冲，倒序行）

void InitDibHeader(BITMAPINFOHEADER* h) {
    h->biSize = sizeof(BITMAPINFOHEADER);
    h->biWidth = kW;
    h->biHeight = kH;  // 正 = bottom-up
    h->biPlanes = 1;
    h->biBitCount = 8;
    h->biCompression = BI_RGB;
}

void ExportPng() {
    char path[260];
    std::time_t t = std::time(nullptr);
    struct tm tmv;
    localtime_s(&tmv, &t);
    std::snprintf(path, sizeof(path), "rlcd-screen-%04d%02d%02d-%02d%02d%02d.png",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    if (rlcd_sim::WritePngFile(path, g_app.framebuffer(), kW, kH)) {
        std::printf("PNG 已导出：%s\n", path);
    } else {
        std::printf("PNG 导出失败：%s\n", path);
    }
}

uint32_t WallMs() { return static_cast<uint32_t>(GetTickCount()); }

int KeyIdFromVk(WPARAM vk) {
    if (vk == VK_RIGHT || vk == 'B') return 0;  // BOOT
    if (vk == VK_LEFT || vk == 'K') return 1;   // KEY
    return -1;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER: {
            g_app.Step(WallMs());
            HDC hdc = GetDC(hwnd);
            // 帧缓冲（0/255 灰度）→ 倒序行填入 DIB → 2× 最近邻放大
            BITMAPINFO* bmi = reinterpret_cast<BITMAPINFO*>(g_dib.data());
            uint8_t* pixels = g_dib.data() + sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD);
            const uint8_t* fb = g_app.framebuffer();
            for (int y = 0; y < kH; ++y) {
                // DIB bottom-up：第 y 行（自顶）存到 pixels 的第 (kH-1-y) 行
                std::memcpy(pixels + static_cast<size_t>(kH - 1 - y) * kW,
                            fb + static_cast<size_t>(y) * kW, kW);
            }
            SetStretchBltMode(hdc, BLACKONWHITE);  // 最近邻式整数放大（1-bit 无灰度插值）
            StretchDIBits(hdc, 0, 0, kW * kScale, kH * kScale,
                          0, 0, kW, kH, pixels, bmi, DIB_RGB_COLORS, SRCCOPY);
            ReleaseDC(hwnd, hdc);
            return 0;
        }
        case WM_KEYDOWN: {
            if (wp == VK_ESCAPE) { PostQuitMessage(0); return 0; }
            if (wp == 'P') { ExportPng(); return 0; }
            if (lp & (1 << 30)) return 0;  // 自动重复：长按由 C++ 状态机计时
            int id = KeyIdFromVk(wp);
            if (id == 0 && !g_boot_held) {
                g_boot_held = true;
                g_app.PressDown(rlcd_ui::Key::kBoot, WallMs());
            }
            if (id == 1 && !g_user_held) {
                g_user_held = true;
                g_app.PressDown(rlcd_ui::Key::kUser, WallMs());
            }
            return 0;
        }
        case WM_KEYUP: {
            int id = KeyIdFromVk(wp);
            if (id == 0 && g_boot_held) {
                g_boot_held = false;
                g_app.PressUp(rlcd_ui::Key::kBoot, WallMs());
            }
            if (id == 1 && g_user_held) {
                g_user_held = false;
                g_app.PressUp(rlcd_ui::Key::kUser, WallMs());
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;  // 全量重绘，免闪烁
        // ---- 工单 63：鼠标 → 触摸注入（点击=tap / 水平拖拽=滑 / 按住=长按 /
        // 连点=双击；手势判定在同源 TouchGestureModel，本层只做坐标折算）----
        case WM_LBUTTONDOWN: {
            SetCapture(hwnd);
            g_touch_down = true;
            g_app.TouchSample(GET_X_LPARAM(lp) / kScale, GET_Y_LPARAM(lp) / kScale,
                              true, WallMs());
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (g_touch_down) {
                g_app.TouchSample(GET_X_LPARAM(lp) / kScale, GET_Y_LPARAM(lp) / kScale,
                                  true, WallMs());
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_touch_down) {
                g_touch_down = false;
                ReleaseCapture();
                g_app.TouchSample(GET_X_LPARAM(lp) / kScale, GET_Y_LPARAM(lp) / kScale,
                                  false, WallMs());
            }
            return 0;
        }
        case WM_CAPTURECHANGED: {
            if (g_touch_down) {  // 捕获丢失（系统级）：合成抬起，防序列悬挂
                g_touch_down = false;
                g_app.TouchSample(0, 0, false, WallMs());
            }
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    // 控制台日志（printf）在 GUI 子系统下重定向到附加控制台；无控制台则静默
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"RlcdSimWin32";
    RegisterClassW(&wc);

    RECT rect = {0, 0, kW * kScale, kH * kScale};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX), FALSE);
    HWND hwnd = CreateWindowW(L"RlcdSimWin32",
                              L"RLCD Simulator (Win32) \u2014 400x300 1-bit",
                              (WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX)),
                              CW_USEDEFAULT, CW_USEDEFAULT,
                              rect.right - rect.left, rect.bottom - rect.top,
                              nullptr, nullptr, hInstance, nullptr);
    ShowWindow(hwnd, nCmdShow);

    // DIB：头 + 256 灰阶调色板 + kW*kH 像素
    g_dib.resize(sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD) + static_cast<size_t>(kW) * kH);
    BITMAPINFO* bmi = reinterpret_cast<BITMAPINFO*>(g_dib.data());
    InitDibHeader(&bmi->bmiHeader);
    for (int i = 0; i < 256; ++i) {
        bmi->bmiColors[i].rgbRed = static_cast<BYTE>(i);
        bmi->bmiColors[i].rgbGreen = static_cast<BYTE>(i);
        bmi->bmiColors[i].rgbBlue = static_cast<BYTE>(i);
        bmi->bmiColors[i].rgbReserved = 0;
    }

    g_app.Init(WallMs());
    SetTimer(hwnd, 1, 16, nullptr);  // ~60fps 泵

    MSG m;
    while (GetMessage(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessage(&m);
    }
    KillTimer(hwnd, 1);
    return 0;
}
