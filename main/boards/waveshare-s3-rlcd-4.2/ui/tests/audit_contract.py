#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""contract 审计（工单 14 建立；工单 15 收敛：legacy 音乐页拆除）：expand–contract 的 contract 阶段守门。

三类检查，全部通过退出码 0，否则 1：
  A. legacy 引用清零——旧天气站页 / 旧音乐页（music_ui.cc + legacy_music_page 包装）/
     DisplayMode 轮换 / USER 键旧语义 / 04 号票双路径守卫的全部符号在板级源码
     （*.c/*.cc/*.h，不含 sim、ui/tests）中零出现；legacy 文件已删除。
  B. 框架页注册完整性——ui_host.cc 注册全部 14 个页面（9 槽位中已交付的 +
     menu/hello/listdemo/webcfg + 工单 15 音乐 + 工单 16 录音机 + 工单 17 图片 +
     工单 41 日视图），且开机默认导航到主菜单。
  C. 按键单路径化——板级 .cc 的 iot_button 只保留 OnPressDown/OnPressUp
     喂 PostRawKey（语义事件唯一来源 = KeyStateMachine），不再挂任何
     OnClick/OnLongPress/OnDoubleClick 语义回调。

用法：python audit_contract.py   （run_tests.ps1 自动调用）
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD_DIR = os.path.abspath(os.path.join(HERE, "..", ".."))

# 扫描范围：板级目录全部 C/C++ 源文件；排除模拟器与测试自身
EXCLUDE_DIRS = {os.path.join(BOARD_DIR, "sim"), HERE}
SCAN_EXT = (".c", ".cc", ".cpp", ".h", ".hpp")

# ---------- A. legacy 引用清零 ----------

# 词边界匹配（music_emotion_label_ 之类带前缀的幸存者不会误伤）。
# 两级作用域：
# - GLOBAL：机制/类型/函数级符号，板级全部源码（含 ui/、managers/）零出现；
# - TOPLEVEL_ONLY：legacy 天气站 LVGL 成员名，只扫板级顶层文件——框架页面
#   （ui/apps/chat_page 等）拥有同名的自有成员（emotion_label_ 等），属合法。
GLOBAL_BANNED = [
    # DisplayMode 轮换机制
    "DisplayMode", "MODE_WEATHER", "MODE_MUSIC", "display_mode_",
    "CycleDisplayMode", "ApplyDisplayMode", "SetLegacyPagesVisible", "IsMusicMode",
    # 旧天气站页面构建
    "SetupWeatherUI", "weather_page_",
    # 旧天气站附属能力（系统信息滚动 / 日程卡 / 数据刷新快捷键）
    "GetChatStatusLabel", "SetShowingSystemInfo", "showing_system_info_",
    "RefreshScheduleDisplay", "RefreshScheduleDisplayInternal",
    "LoadScheduleFromStore", "ShowSystemInfo", "RefreshAllData",
    # legacy 天气镜像缓存（工单 12 起仅喂旧天气站，contract 后零读者）
    "WeatherManager", "weather_manager.h", "WeatherData", "updateFromExternal",
    # 04 号票 legacy 按键双路径守卫（按键单路径化后零调用者）
    "IsFrameworkPageActive",
    # 02 号票临时验收入口（开机默认已改为主菜单）
    "RLCD_UI_HELLO_TEST",
    # 旧数据任务名（17 字符超 FreeRTOS 任务名上限，随 legacy 喂数路径更名）
    "weather_ui_update",
    # 旧音乐页（工单 15 拆除：Display 持有的 LVGL 树 + 过渡包装页 + 显隐机制）
    "SetupMusicUI", "SetMusicPageVisible", "LegacyMusicPage", "legacy_music_page",
    "music_page_", "music_title_label_", "music_artist_label_",
    "music_lyric_prev_label_", "music_lyric_label_", "music_lyric_next_label_",
    "music_progress_bar_", "music_progress_label_", "music_time_label_",
    "music_sensor_label_", "music_chat_status_label_", "music_emotion_label_",
    "music_emotion_img_", "music_wifi_icon_img_", "music_battery_icon_img_",
    "music_battery_pct_label_",
]
TOPLEVEL_BANNED = [
    # 旧天气站控件成员（仅板级顶层文件禁用；框架页面自有同名成员合法）
    "time_label_", "day_label_", "date_num_label_", "weather_label_",
    "sensor_label_", "chat_card_", "chat_status_label_", "emotion_label_",
    "emotion_img_", "schedule_list_label_",
    "wifi_icon_img_", "battery_icon_img_", "battery_pct_label_",
]
BANNED_RES = [(s, re.compile(r"\b" + re.escape(s))) for s in GLOBAL_BANNED]
TOPLEVEL_RES = [(s, re.compile(r"\b" + re.escape(s))) for s in TOPLEVEL_BANNED]

BANNED_FILES = [
    "weather_ui.cc",
    os.path.join("managers", "weather_manager.h"),
    os.path.join("managers", "weather_manager.cc"),
    # 工单 15：旧音乐页 + 过渡包装页已删除
    "music_ui.cc",
    os.path.join("ui", "host", "legacy_music_page.h"),
    os.path.join("ui", "host", "legacy_music_page.cc"),
]

# 幸存者正向检查（工单 15 后）：AI 推流链路改经 MusicFeed 桥接 + 统一路由，
# 呈现面 = 框架音乐页（ui/apps/music_page.*）
REQUIRED_SURVIVORS = [
    ("custom_lcd_display.cc", "SwitchToMusicPage"),
    ("custom_lcd_display.cc", "MusicPage::kPageId"),
    ("custom_lcd_display.cc", "MusicFeedOnLyric"),
    ("ui/host/device_services.cc", "MusicFeedBridge"),
    ("ui/apps/music_page.cc", "MusicSource"),
]

# ---------- B. 框架页注册完整性 ----------

UI_HOST_CC = os.path.join("ui", "host", "ui_host.cc")
REQUIRED_PAGES = [
    "MenuPage", "HomePage", "MemoPage", "ChatPage", "SettingsPage", "CalendarPage",
    "DayViewPage", "WorldClockPage", "WeatherPage", "PomodoroPage", "RecorderPage",
    "WebConfigPage", "HelloPage", "ListDemoPage", "MusicPage", "PicsPage",
]
# 工单 43：开机默认 = 主页仪表盘（启动页/常驻根页/对话页三位一体）
BOOT_NAV_RE = re.compile(r"ExecuteNavigate\(\s*HomePage::kPageId\s*\)")

# ---------- C. 按键单路径化 ----------

BOARD_MAIN_CC = "waveshare-s3-rlcd-4.2.cc"
BANNED_BUTTON_HOOKS = [r"\.OnClick\(", r"\.OnLongPress\(", r"\.OnDoubleClick\("]
REQUIRED_BUTTON_HOOKS = [
    re.compile(r"boot_button_\.OnPressDown\("),
    re.compile(r"boot_button_\.OnPressUp\("),
    re.compile(r"user_button_\.OnPressDown\("),
    re.compile(r"user_button_\.OnPressUp\("),
    re.compile(r"PostRawKey\(rlcd_ui::Key::kBoot"),
    re.compile(r"PostRawKey\(rlcd_ui::Key::kUser"),
]


def iter_sources():
    for root, dirs, files in os.walk(BOARD_DIR):
        dirs[:] = [d for d in dirs
                   if os.path.join(root, d) not in EXCLUDE_DIRS
                   and not any(os.path.join(root, d).startswith(x) for x in EXCLUDE_DIRS)]
        for name in sorted(files):
            if name.endswith(SCAN_EXT):
                yield os.path.join(root, name)


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def main():
    failures = []

    print("=" * 72)
    print("contract 审计（工单 14）：legacy 清零 / 注册完整性 / 按键单路径")
    print("=" * 72)

    # A1. 禁用文件
    for rel in BANNED_FILES:
        if os.path.exists(os.path.join(BOARD_DIR, rel)):
            failures.append(f"[A] legacy 文件仍存在: {rel}")
        else:
            print(f"[A][OK] 已删除: {rel}")

    # A2. 禁用符号（GLOBAL 全量扫描 + 控件成员只扫板级顶层）
    hits = []
    for path in iter_sources():
        rel = os.path.relpath(path, BOARD_DIR)
        toplevel = os.path.dirname(path) == BOARD_DIR
        for lineno, line in enumerate(read(path).splitlines(), 1):
            for sym, rx in BANNED_RES:
                if rx.search(line):
                    hits.append(f"[A] 禁用符号 {sym}: {rel}:{lineno}: {line.strip()[:90]}")
            if toplevel:
                for sym, rx in TOPLEVEL_RES:
                    if rx.search(line):
                        hits.append(f"[A] 禁用符号 {sym}: {rel}:{lineno}: {line.strip()[:90]}")
    if hits:
        failures.extend(hits)
    else:
        print(f"[A][OK] {len(GLOBAL_BANNED) + len(TOPLEVEL_BANNED)} 个 legacy 禁用符号零出现")

    # A3. 幸存者正向检查
    for rel, token in REQUIRED_SURVIVORS:
        path = os.path.join(BOARD_DIR, rel)
        if not os.path.exists(path) or token not in read(path):
            failures.append(f"[A] 幸存者链断裂: {rel} 缺少 {token}")
    if not any(f.startswith("[A] 幸存者") for f in failures):
        print(f"[A][OK] 音乐推流链路完整（MusicFeed 桥接 + 统一路由，工单 15）")

    # B. 注册完整性 + 开机默认主菜单
    host_path = os.path.join(BOARD_DIR, UI_HOST_CC)
    host_src = read(host_path) if os.path.exists(host_path) else ""
    if not host_src:
        failures.append(f"[B] 找不到 {UI_HOST_CC}")
    else:
        missing = [cls for cls in REQUIRED_PAGES
                   if not re.search(r"\bg_registry\.Register\(&\w+\)", host_src)
                   or not re.search(r"static\s+" + cls + r"\s+\w+", host_src)]
        for cls in missing:
            failures.append(f"[B] ui_host.cc 未注册页面: {cls}")
        if not missing:
            print(f"[B][OK] {len(REQUIRED_PAGES)} 个页面注册齐全")
        if not BOOT_NAV_RE.search(host_src):
            failures.append("[B] ui_host.cc 缺少开机默认导航 ExecuteNavigate(HomePage::kPageId)")
        else:
            print("[B][OK] 开机默认 = 主页仪表盘（工单 43）")

    # C. 按键单路径化
    board_path = os.path.join(BOARD_DIR, BOARD_MAIN_CC)
    board_src = read(board_path) if os.path.exists(board_path) else ""
    if not board_src:
        failures.append(f"[C] 找不到 {BOARD_MAIN_CC}")
    else:
        for pat in BANNED_BUTTON_HOOKS:
            for m in re.finditer(pat, board_src):
                lineno = board_src[:m.start()].count("\n") + 1
                failures.append(f"[C] 板级仍存在 iot_button 语义回调 {pat}: L{lineno}")
        for rx in REQUIRED_BUTTON_HOOKS:
            if not rx.search(board_src):
                failures.append(f"[C] 板级缺少原始按键通道: {rx.pattern}")
        if not any(f.startswith("[C]") for f in failures):
            print("[C][OK] 按键单路径化：仅 OnPressDown/OnPressUp → PostRawKey")

    print("=" * 72)
    if failures:
        print(f"contract 审计失败：{len(failures)} 处违规")
        for f in failures:
            print("  " + f)
        return 1
    print("contract 审计通过：legacy 清零 + 注册完整 + 按键单路径")
    return 0


if __name__ == "__main__":
    sys.exit(main())
