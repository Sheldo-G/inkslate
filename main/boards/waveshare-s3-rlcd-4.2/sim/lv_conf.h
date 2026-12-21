/**
 * @file lv_conf.h
 * 模拟器专用 LVGL 9.4 配置（工单 03）。
 *
 * 设备端没有 lv_conf.h（CONFIG_LV_CONF_SKIP=y，由 sdkconfig Kconfig 生成），
 * 本文件是宿主构建（WASM/SDL/测试）的唯一配置来源。
 *
 * ── 与设备 sdkconfig 的对齐清单（差异 = 模拟器与真机渲染不一致的直接来源）──
 * 下列取值逐项抄自 sdkconfig 的 81 个 CONFIG_LV_* 项（2026-12 基线），
 * 只显式写出"偏离 LVGL 内部默认值"或"渲染敏感"的项，其余靠 lv_conf_internal.h 默认。
 *
 * | sdkconfig                          | 本文件                          | 备注 |
 * |------------------------------------|---------------------------------|------|
 * | LV_COLOR_DEPTH=16                  | 16                              | RGB565→flush 阈值转 1-bit |
 * | LV_USE_CLIB_MALLOC/STRING/SPRINTF  | LV_STDLIB_CLIB ×3               | 与设备同用 C 库分配器 |
 * | LV_USE_OS=(none)                   | LV_OS_NONE（默认）              | 单线程 |
 * | LV_DEF_REFR_PERIOD=33              | 33                              | |
 * | LV_DPI_DEF=130                     | 130                             | |
 * | LV_DRAW_BUF_STRIDE_ALIGN=1         | 1                               | |
 * | LV_DRAW_BUF_ALIGN=4                | 4                               | |
 * | LV_DRAW_SW_SUPPORT_*=y（全 10 项） | 全 1（含 I1，阈值 127）         | RGB565_SWAPPED 设备未开=内部默认 |
 * | LV_DRAW_SW_DRAW_UNIT_CNT=1         | 1                               | |
 * | LV_DRAW_SW_COMPLEX=y               | 1                               | 圆角/阴影 |
 * | LV_DRAW_SW_SHADOW_CACHE_SIZE=0     | 0                               | |
 * | LV_DRAW_SW_CIRCLE_CACHE_SIZE=4     | 4                               | 圆角光栅一致 |
 * | LV_USE_DRAW_SW_ASM=0               | LV_DRAW_SW_ASM_NONE             | 设备无汇编路径 |
 * | LV_USE_ASSERT_NULL/MALLOC/STYLE=y  | 1/1/1 + assert.h                | |
 * | LV_CACHE_DEF_SIZE=0                | 0                               | |
 * | LV_IMAGE_HEADER_CACHE_DEF_CNT=0    | 0                               | |
 * | LV_GRADIENT_MAX_STOPS=2            | 2                               | |
 * | LV_COLOR_MIX_ROUND_OFS=128         | 128 ←偏离模板默认 0             | 颜色混合舍入，影响抗锯齿→阈值边界像素 |
 * | LV_ATTRIBUTE_MEM_ALIGN_SIZE=1    | 1                               | |
 * | LV_FONT_MONTSERRAT_14=y + DEFAULT  | 1 + &lv_font_montserrat_14      | LVGL 兜底字体 |
 * | LV_FONT_FMT_TXT_LARGE=y            | 1 ←关键                         | 大 CJK 字体，32 位索引 |
 * | LV_TXT_ENC_UTF8=y                  | 1（默认）                       | |
 * | LV_TXT_BREAK_CHARS=" ,.;:-_)}"     | 同（默认）                      | |
 * | LV_TXT_LINE_BREAK_LONG_LEN=0       | 0（默认）                       | |
 * | LV_TXT_COLOR_CMD="#"               | '#'（默认）                     | |
 * | LV_WIDGETS_HAS_DEFAULT_VALUE=y     | 1（默认）                       | |
 * | LV_USE_ARC/ARCLABEL/BAR/BUTTON/    | 全 1（显式列出）                | ARCLABEL/IMAGEBUTTON 模板默认 0 |
 * | BUTTONMATRIX/CANVAS/CHECKBOX/      |                                 | |
 * | DROPDOWN/IMAGE/IMAGEBUTTON/LABEL/  |                                 | |
 * | LINE/ROLLER/SCALE/SLIDER/SWITCH/   |                                 | |
 * | TEXTAREA/TABLE                     |                                 | |
 * | LV_LABEL_TEXT_SELECTION=y          | 1 ←模板默认 0                   | |
 * | LV_LABEL_LONG_TXT_HINT=y           | 1（默认）                       | |
 * | LV_LABEL_WAIT_CHAR_COUNT=3         | 3（默认）                       | |
 * | LV_TEXTAREA_DEF_PWD_SHOW_TIME=1500 | 1500（默认）                    | |
 * | LV_USE_THEME_DEFAULT=y GROW=y      | 1/1（默认）                     | |
 * | LV_THEME_DEFAULT_TRANSITION_TIME=80| 80（默认）                      | |
 * | LV_USE_THEME_SIMPLE=y              | 1（默认）                       | |
 * | LV_USE_FLEX=y / LV_USE_GRID=y      | 1/1（默认）                     | |
 * | LV_FS_DEFAULT_DRIVER_LETTER=0      | '\0'（默认）                    | |
 * | LV_USE_LODEPNG=y                   | 1 ←模板默认 0                   | |
 * | LV_USE_SNAPSHOT=y                  | 1 ←模板默认 0                   | |
 * | LV_USE_IMGFONT=y                   | 1 ←模板默认 0                   | |
 * | LV_USE_OBSERVER=y                  | 1（默认）                       | |
 * | LV_USE_QRCODE=y                    | 1 ←模板默认 0（工单 08 两端同开） | webcfg 页 URL 二维码 |
 * | LV_USE_TJPGD=1                     | 0（设备不用 LVGL 级 JPEG 解码）   | 工单 17 模拟器专用差异：
 *                                       MockPics 直接调 LVGL 树内 ChaN TJpgDec（src/libs/tjpgd）
 *                                       解码 fixture；真机走 host/pic_store 的 esp_new_jpeg
 *                                       （SIMD + 8 倍数 scale），不经 LVGL 解码器。两端页面/
 *                                       缩放/抖动管线同源，解码器差异 1-bit 量化后不可见 |
 *
 * 未逐项验证项：draw/stride 对齐之外的内部缓存尺寸、日志级别（设备 LV_USE_LOG 未开=0），
 * 差异对 1-bit 输出影响可忽略（探索笔记 05 §1）。改设备 sdkconfig LVGL 项时必须同步本文件。
 */

#ifndef LV_CONF_H
#define LV_CONF_H

/*====================
 * COLOR / MEMORY
 *====================*/
#define LV_COLOR_DEPTH 16

#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_USE_OS   LV_OS_NONE

#define LV_DEF_REFR_PERIOD  33
#define LV_DPI_DEF          130

#define LV_DRAW_BUF_STRIDE_ALIGN  1
#define LV_DRAW_BUF_ALIGN         4

/* 颜色混合舍入偏移：设备 128（模板默认 0）——抗锯齿边缘像素落黑/落白的分界，
 * 直接决定 1-bit 阈值化后的字形粗细，必须一致 */
#define LV_COLOR_MIX_ROUND_OFS  128

#define LV_GRADIENT_MAX_STOPS   2
#define LV_ATTRIBUTE_MEM_ALIGN_SIZE 1

/*====================
 * SOFTWARE RENDERER
 *====================*/
#define LV_USE_DRAW_SW  1
#define LV_DRAW_SW_SUPPORT_RGB565       1
#define LV_DRAW_SW_SUPPORT_RGB565A8     1
#define LV_DRAW_SW_SUPPORT_RGB888       1
#define LV_DRAW_SW_SUPPORT_XRGB8888     1
#define LV_DRAW_SW_SUPPORT_ARGB8888     1
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 1
#define LV_DRAW_SW_SUPPORT_L8           1
#define LV_DRAW_SW_SUPPORT_AL88         1
#define LV_DRAW_SW_SUPPORT_A8           1
#define LV_DRAW_SW_SUPPORT_I1           1
#define LV_DRAW_SW_I1_LUM_THRESHOLD     127

#define LV_DRAW_SW_DRAW_UNIT_CNT    1
#define LV_DRAW_SW_COMPLEX          1
#define LV_DRAW_SW_SHADOW_CACHE_SIZE 0
#define LV_DRAW_SW_CIRCLE_CACHE_SIZE 4
#define LV_USE_DRAW_SW_ASM          LV_DRAW_SW_ASM_NONE

/*====================
 * ASSERTS / CACHE
 *====================*/
#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1
#define LV_USE_ASSERT_STYLE         1
#define LV_ASSERT_HANDLER_INCLUDE   <assert.h>
#define LV_ASSERT_HANDLER           while(1);

#define LV_CACHE_DEF_SIZE               0
#define LV_IMAGE_HEADER_CACHE_DEF_CNT   0

/*====================
 * FONTS
 *====================*/
#define LV_FONT_MONTSERRAT_14   1
#define LV_FONT_DEFAULT         &lv_font_montserrat_14
/* 大 CJK 字体必需（font_uni16_global 4061 全角 1bpp；47 R3 B6 后 PuHui 清零） */
#define LV_FONT_FMT_TXT_LARGE   1
#define LV_USE_FONT_COMPRESSED  0
/* 47 R3 B6（决策 c 收尾）：fallback=NULL 后缺字 = tofu 占位框（可见 cues），非静默跳过 */
#define LV_USE_FONT_PLACEHOLDER 1

/*====================
 * TEXT
 *====================*/
#define LV_TXT_ENC_UTF8 1
#define LV_TXT_BREAK_CHARS " ,.;:-_)}"
#define LV_TXT_LINE_BREAK_LONG_LEN 0
#define LV_TXT_COLOR_CMD "#"
#define LV_WIDGETS_HAS_DEFAULT_VALUE 1

/*====================
 * WIDGETS（与设备 sdkconfig 逐项一致）
 *====================*/
#define LV_USE_ARC          1
#define LV_USE_ARCLABEL     1
#define LV_USE_BAR          1
#define LV_USE_BUTTON       1
#define LV_USE_BUTTONMATRIX 1
#define LV_USE_CANVAS       1
#define LV_USE_CHECKBOX     1
#define LV_USE_DROPDOWN     1
#define LV_USE_IMAGE        1
#define LV_USE_IMAGEBUTTON  1
#define LV_USE_KEYBOARD     0
#define LV_USE_LABEL        1
#define LV_LABEL_TEXT_SELECTION 1
#define LV_LABEL_LONG_TXT_HINT  1
#define LV_LABEL_WAIT_CHAR_COUNT 3
#define LV_USE_LINE         1
#define LV_USE_LIST         0
#define LV_USE_MENU         0
#define LV_USE_MSGBOX       0
#define LV_USE_ROLLER       1
#define LV_USE_SCALE        1
#define LV_USE_SLIDER       1
#define LV_USE_SPAN         0
#define LV_USE_SPINBOX      0
#define LV_USE_SPINNER      0
#define LV_USE_SWITCH       1
#define LV_USE_TABLE        1
#define LV_USE_TABVIEW      0
#define LV_USE_TEXTAREA     1
#define LV_TEXTAREA_DEF_PWD_SHOW_TIME 1500
#define LV_USE_TILEVIEW     0
#define LV_USE_WIN          0

/*====================
 * THEMES / LAYOUTS
 *====================*/
#define LV_USE_THEME_DEFAULT    1
#define LV_THEME_DEFAULT_GROW   1
#define LV_THEME_DEFAULT_TRANSITION_TIME 80
#define LV_USE_THEME_SIMPLE     1
#define LV_USE_THEME_MONO       0
#define LV_USE_FLEX     1
#define LV_USE_GRID     1

/*====================
 * CODECS / EXTRAS
 *====================*/
#define LV_FS_DEFAULT_DRIVER_LETTER '\0'
#define LV_USE_LODEPNG      1
#define LV_USE_LIBPNG       0
#define LV_USE_TJPGD        1  /* 工单 17：编入 ChaN TJpgDec 供 MockPics 解码 fixture（见文件头对齐清单） */
#define LV_USE_LIBJPEG_TURBO 0
#define LV_USE_GIF          0
#define LV_USE_SNAPSHOT     1
#define LV_USE_IMGFONT      1
#define LV_USE_OBSERVER     1
#define LV_USE_QRCODE       1
#define LV_USE_BARCODE      0
#define LV_USE_VECTOR_GRAPHIC 0

/*====================
 * MONITOR / LOG（设备均未开）
 *====================*/
#define LV_USE_SYSMON       0
#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR  0
#define LV_USE_REFR_DEBUG   0
#define LV_USE_LOG          0

#endif  /* LV_CONF_H */
