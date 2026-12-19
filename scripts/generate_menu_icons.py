#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""主菜单 App 图标资产生成器（工单 35）。

为 12 个菜单 App + 1 个通用兜底（app）生成双尺寸点阵图标，另含状态栏
WiFi 图标（on/off）与滑动排布进度点行图：

    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_menu_<id>.c   （13 个，
        每文件含 ui_img_menu_<id>_big 64×64 与 ui_img_menu_<id>_small 32×32）
    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_menu_wifi.c   （20×20 ×2）
    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_menu_dots.c   （114×4 RGB565）

1-bit 屏质量准则（工单 35 设计要求）：
- 图标定义为 64×64 设计空间的矢量图元（圆头线段/圆盘/圆环/圆弧/椭圆弧/圆角矩形），
  主笔画 4.5px（大图标 ≥3px、小图标 = 0.5× → 2.25px ≥2px 达标）；
- 4×4 超采样 + 覆盖率 ≥0.5 形状阈值化（禁 Floyd 抖动：小图标会糊）；
- 端点/拐角全圆角（图元本身即圆盘扫描），避免 45° 单像素阶梯；
- PATCHES 表逐点手工修整（预览检查后维护，脚本可复现）；
- 大/小图标同一份矢量定义等比缩放 → 笔画粗细/圆角/视觉重量天然统一。

格式（与板级既有资产同款约定，参照 generate_weather_icons.py 头注释）：
- App 图标 = LVGL 9 A8（1 字节/像素 alpha 掩模，白=255 图形）。选 A8 而非
  RGB565：菜单卡选中态反白需要黑图标，A8 掩模经 image_recolor 样式着色
  （lv_draw_sw_img.c A8 快速路径 blend color = recolor），一套资产两色复用；
  掩模是二值的（0/255），RGB565→1-bit 阈值管线下无灰边。
- 进度点行 = RGB565（静态白点黑底，无需变色）。
- WiFi 图标 = A8（随状态栏文字同色白）。

纯标准库（math/struct/zlib），无 pip 依赖。重新生成：
    python scripts/generate_menu_icons.py [--preview out_dir] [--contact-sheet out.png]
"""
import argparse
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
OUT_DIR = os.path.join(BOARD, "assets", "icons")

SS = 4            # 超采样倍率（4×4 = 16 样本/像素）
DESIGN = 64.0     # 设计空间边长（大图标 1:1，小图标 0.5×）
BIG = 64
SMALL = 32
THRESH = 8        # 覆盖率阈值：≥8/16 = 0.5

# 笔画宽度下限（小图标）：设计空间笔画 ×0.5 后不得低于 2px（1-bit 屏可读性）
MIN_STROKE_SMALL = 2.0


# ==================== 采样网格 ====================

class Grid:
    """SS 倍超采样二值网格（采样空间坐标 = 输出坐标 × SS）"""

    def __init__(self, size):
        self.size = size
        self.n = size * SS
        self.buf = bytearray(self.n * self.n)

    def _bbox(self, x0, y0, x1, y1):
        n = self.n
        sx0 = max(0, int(math.floor(x0 * SS)))
        sy0 = max(0, int(math.floor(y0 * SS)))
        sx1 = min(n - 1, int(math.ceil(x1 * SS)))
        sy1 = min(n - 1, int(math.ceil(y1 * SS)))
        return sx0, sy0, sx1, sy1

    def stamp(self, x0, y0, x1, y1, inside, mode):
        """对 bbox 内每个采样点调 inside(px, py)（采样空间坐标）；mode=+1 置位 / -1 清除"""
        sx0, sy0, sx1, sy1 = self._bbox(x0, y0, x1, y1)
        buf, n = self.buf, self.n
        for sy in range(sy0, sy1 + 1):
            py = (sy + 0.5) / SS
            row = sy * n
            for sx in range(sx0, sx1 + 1):
                px = (sx + 0.5) / SS
                if inside(px, py):
                    buf[row + sx] = 1 if mode > 0 else 0

    def downsample(self):
        """覆盖率 ≥ THRESH/16 → 1"""
        size, buf, n = self.size, self.buf, self.n
        out = [[0] * size for _ in range(size)]
        for y in range(size):
            for x in range(size):
                cnt = 0
                base = y * SS * n + x * SS
                for dy in range(SS):
                    row = base + dy * n
                    for dx in range(SS):
                        cnt += buf[row + dx]
                out[y][x] = 1 if cnt >= THRESH else 0
        return out


# ==================== 图元（全部输出到 Grid；坐标 = 输出像素空间） ====================

def disc(g, cx, cy, r, mode=1):
    r2 = r * r

    def inside(px, py):
        dx, dy = px - cx, py - cy
        return dx * dx + dy * dy <= r2

    g.stamp(cx - r, cy - r, cx + r, cy + r, inside, mode)


def capsule(g, x0, y0, x1, y1, w, mode=1):
    """圆头线段（笔画基元）：点到线段距离 ≤ w/2"""
    hw = w / 2.0
    vx, vy = x1 - x0, y1 - y0
    seg_len2 = vx * vx + vy * vy

    def inside(px, py):
        dx, dy = px - x0, py - y0
        if seg_len2 <= 1e-9:
            t = 0.0
        else:
            t = (dx * vx + dy * vy) / seg_len2
            t = max(0.0, min(1.0, t))
        cx, cy = dx - t * vx, dy - t * vy
        return cx * cx + cy * cy <= hw * hw

    bx0, by0 = min(x0, x1) - hw, min(y0, y1) - hw
    bx1, by1 = max(x0, x1) + hw, max(y0, y1) + hw
    g.stamp(bx0, by0, bx1, by1, inside, mode)


def poly(g, pts, w, mode=1):
    """圆角折线（圆头+圆连接 = 逐段胶囊的并集）"""
    for i in range(len(pts) - 1):
        capsule(g, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], w, mode)


def ring(g, cx, cy, r, w, mode=1):
    """圆环描边：|dist - r| ≤ w/2"""
    hw = w / 2.0

    def inside(px, py):
        dx, dy = px - cx, py - cy
        d = math.sqrt(dx * dx + dy * dy)
        return abs(d - r) <= hw

    g.stamp(cx - r - hw, cy - r - hw, cx + r + hw, cy + r + hw, inside, mode)


def arc(g, cx, cy, r, a0_deg, a1_deg, w, mode=1):
    """圆弧描边（圆头端点）：圆盘沿参数曲线扫描，步距 ≤ w/3 保证连续。
    屏幕坐标系 y 向下：角度 0°=+x，90°=+y（下），顺时针递增。"""
    hw = w / 2.0
    span = math.radians(a1_deg - a0_deg)
    steps = max(2, int(abs(span) * r / (w / 3.0)) + 1)
    for i in range(steps + 1):
        a = math.radians(a0_deg) + span * i / steps
        disc(g, cx + r * math.cos(a), cy + r * math.sin(a), hw, mode)


def ellipse_stroke(g, cx, cy, rx, ry, w, mode=1):
    """椭圆描边（经纬线用）：圆盘沿参数椭圆扫描"""
    hw = w / 2.0
    circ = 2 * math.pi * math.sqrt((rx * rx + ry * ry) / 2.0)  # Ramanujan 近似
    steps = max(24, int(circ / (w / 3.0)))
    for i in range(steps):
        a = 2 * math.pi * i / steps
        disc(g, cx + rx * math.cos(a), cy + ry * math.sin(a), hw, mode)


def rrect(g, x0, y0, x1, y1, r, mode=1):
    """实心圆角矩形"""
    r = min(r, (x1 - x0) / 2.0, (y1 - y0) / 2.0)
    corners = [(x0 + r, y0 + r), (x1 - r, y0 + r), (x0 + r, y1 - r), (x1 - r, y1 - r)]

    def inside(px, py):
        if x0 <= px <= x1 and y0 + r <= py <= y1 - r:
            return True
        if y0 <= py <= y1 and x0 + r <= px <= x1 - r:
            return True
        for cx, cy in corners:
            dx, dy = px - cx, py - cy
            if dx * dx + dy * dy <= r * r:
                return True
        return False

    g.stamp(x0, y0, x1, y1, inside, mode)


def rrect_stroke(g, x0, y0, x1, y1, r, w, mode=1):
    """圆角矩形描边 = 外填充 − 内填充（内圆角 = r − w，不小于 0）"""
    rrect(g, x0, y0, x1, y1, r, mode)
    ri = max(0.0, r - w)
    rrect(g, x0 + w, y0 + w, x1 - w, y1 - w, ri, -mode)


# ==================== 图标矢量定义（64×64 设计空间） ====================
# 图元列表：(func, args)；按序施加（先轮廓后细节；rrect_stroke 的内挖只影响自身）
# 风格纪律：主笔画 W=4.5，次笔画 3.0~3.5，实心细节 r≥2.2；全圆角端点。

W = 4.5   # 主笔画（大 4.5px / 小 2.25px）
W2 = 3.2  # 次笔画（大 3.2px / 小 1.6→钳 2.0px）


def ops_chat(variant="big"):
    """AI 对话槽图标（Round 2 用户批注改型）：主页房子——尖顶+墙体一笔闭合
    轮廓（圆角连接），门为实心圆头矩形落底与墙基融合。"""
    o = []
    # 屋顶（檐口出挑墙体外）+ 墙体/墙基（顶部开口接屋顶）+ 门
    o.append((poly, (((8, 33), (32, 11), (56, 33)), W)))
    o.append((poly, (((15, 28), (15, 54), (49, 54), (49, 28)), W)))
    o.append((rrect, (27, 40, 37, 54, 3)))   # 门
    return o


def ops_weather(variant="big"):
    o = []
    # 太阳（右上，被云半掩）
    o.append((disc, (43, 19, 7)))
    for k in range(8):
        a = math.radians(k * 45 + 22.5)
        o.append((capsule, (43 + 10.5 * math.cos(a), 19 + 10.5 * math.sin(a),
                            43 + 15 * math.cos(a), 19 + 15 * math.sin(a), W2)))
    # 云（实心，左下前景）：三团圆弧 + 平底
    o.append((disc, (18, 41, 8.5)))
    o.append((disc, (29, 36, 11)))
    o.append((disc, (40, 41.5, 7.5)))
    o.append((rrect, (9.5, 41, 47.5, 49.5, 4)))
    return o


def ops_worldclock(variant="big"):
    o = []
    o.append((ring, (32, 32, 25, W)))                 # 外圈
    o.append((ellipse_stroke, (32, 32, 10.5, 25, W2)))  # 中央经线（竖椭圆）
    o.append((capsule, (8, 32, 56, 32, W2)))          # 赤道
    o.append((capsule, (12.5, 19, 51.5, 19, 2.8)))    # 北纬线
    o.append((capsule, (12.5, 45, 51.5, 45, 2.8)))    # 南纬线
    return o


def ops_calendar(variant="big"):
    o = []
    o.append((rrect_stroke, (7, 11, 57, 57, 7, W)))   # 月历本体
    o.append((capsule, (7, 25.5, 57, 25.5, 3.5)))     # 表头分隔线
    o.append((capsule, (20, 5, 20, 16, W)))           # 左挂环
    o.append((capsule, (44, 5, 44, 16, W)))           # 右挂环
    for x, y in ((19, 35), (32, 35), (45, 35), (19, 46), (45, 46)):
        o.append((disc, (x, y, 2.4)))                  # 普通日
    o.append((rrect, (27.5, 41.5, 36.5, 50.5, 2.2)))  # 标记日（实心圆角方块）
    return o


def ops_music(variant="big"):
    o = []
    o.append((disc, (18, 48, 7)))                     # 左符头
    o.append((disc, (44, 42, 7)))                     # 右符头
    o.append((capsule, (24, 48, 24, 15, 4)))          # 左符干
    o.append((capsule, (50, 42, 50, 9, 4)))           # 右符干
    o.append((capsule, (24, 15, 50, 9, 5.5)))         # 符梁（右上斜）
    return o


def ops_pomodoro(variant="big"):
    """番茄钟槽图标（Round 2 用户批注改型）：番茄轮廓（圆果+蒂/萼叶搭肩）
    内嵌时钟指针；大尺寸加 12/3/6/9 刻度与上萼叶，小尺寸简化防糊。"""
    small = variant == "small"
    o = []
    o.append((ring, (32, 37, 19, W)))                 # 果体轮廓
    o.append((capsule, (32, 9, 32, 15, 4.5)))         # 蒂（茎，止于果肩不探入）
    if not small:
        # 萼叶（小尺寸省去：0.5× 后与果肩糊成一团）
        o.append((capsule, (32, 14, 21, 17, 4.5)))    # 左萼叶（尖角伸出果肩外）
        o.append((capsule, (32, 14, 43, 17, 4.5)))    # 右萼叶
    o.append((capsule, (32, 37, 32, 29, W2)))         # 分针（上，短于半径防与蒂视觉连线）
    o.append((capsule, (32, 37, 39, 43, W2)))         # 时针（右下）
    o.append((disc, (32, 37, 2.6)))                   # 中心轴
    if not small:
        for ang in (0, 90, 180, 270):                 # 12/3/6/9 刻度（内圈短条）
            a = math.radians(ang)
            o.append((capsule, (32 + 13 * math.cos(a), 37 + 13 * math.sin(a),
                                32 + 16 * math.cos(a), 37 + 16 * math.sin(a), 2.5)))
    return o


def ops_recorder(variant="big"):
    o = []
    o.append((capsule, (32, 14, 32, 28, 14)))         # 咪头（粗胶囊）
    o.append((arc, (32, 30, 16, 15, 165, W)))         # 支架弧（左右下包）
    o.append((capsule, (32, 46, 32, 53, 4)))          # 立杆
    o.append((capsule, (22, 55.5, 42, 55.5, W)))      # 底座
    return o


def ops_pics(variant="big"):
    o = []
    o.append((rrect_stroke, (6, 12, 58, 52, 6, W)))   # 相框
    o.append((disc, (19, 24, 4)))                     # 太阳
    o.append((poly, (((12, 46), (24, 33), (33, 42), (45, 27), (53, 36)), 4)))  # 双峰山景
    return o


def ops_settings(variant="big"):
    o = []
    o.append((ring, (32, 32, 13.5, W)))               # 齿轮环
    for k in range(8):                                 # 8 齿（径向圆头短条）
        a = math.radians(k * 45 + 22.5)
        o.append((capsule, (32 + 15 * math.cos(a), 32 + 15 * math.sin(a),
                            32 + 21 * math.cos(a), 32 + 21 * math.sin(a), 5.5)))
    return o


def ops_hello(variant="big"):
    o = []
    o.append((ring, (32, 32, 24, W)))                 # 脸轮廓
    o.append((disc, (23, 26, 3.2)))                   # 左眼
    o.append((disc, (41, 26, 3.2)))                   # 右眼
    o.append((arc, (32, 31, 14, 30, 150, 4)))         # 微笑（下弧）
    return o


def ops_listdemo(variant="big"):
    o = []
    for y in (18, 32, 46):                             # 三行列表
        o.append((disc, (13, y, 3.2)))                 # 行首圆点
        o.append((capsule, (23, y, 52, y, W)))         # 行线
    return o


def ops_webcfg(variant="big"):
    o = []
    small = variant == "small"
    # 三个定位图案（QR finder：外框 + 实心中心）。小尺寸中心块缩小，
    # 否则 0.5× 后外框内孔（6px）与中心块（3px）间隙 <2px 被阈值填实。
    center = 4.0 if small else 6.0
    for x0, y0 in ((7, 7), (41, 7), (7, 41)):
        o.append((rrect_stroke, (x0, y0, x0 + 16, y0 + 16, 3, 3.2)))
        c0 = 8.0 - center / 2.0
        o.append((rrect, (x0 + c0, y0 + c0, x0 + c0 + center, y0 + c0 + center, 1.5)))
    # 数据模块（右下象限 + 顶部/左侧零星，QR 纹样意象）。小尺寸去掉间距
    # 过近的模块（0.5× 后 <2px 间隙会粘连成条）。
    mods = ((29, 11), (35, 19), (11, 29), (19, 35),
            (29, 29), (40, 29), (51, 29),
            (29, 40), (51, 40),
            (29, 51), (40, 51), (51, 51), (40, 40))
    if not small:
        mods = mods + ((44, 40),)
    for x, y in mods:
        o.append((rrect, (x, y, x + 5, y + 5, 1.2)))
    return o


def ops_app(variant="big"):
    """通用兜底（未来新页面未配图标时）：四宫格 App 意象"""
    o = []
    for x0, y0 in ((13, 13), (37, 13), (13, 37), (37, 37)):
        o.append((rrect, (x0, y0, x0 + 14, y0 + 14, 3.5)))
    return o


ICONS = [
    ("chat", ops_chat),
    ("weather", ops_weather),
    ("worldclock", ops_worldclock),
    ("calendar", ops_calendar),
    ("music", ops_music),
    ("pomodoro", ops_pomodoro),
    ("recorder", ops_recorder),
    ("pics", ops_pics),
    ("settings", ops_settings),
    ("hello", ops_hello),
    ("listdemo", ops_listdemo),
    ("webcfg", ops_webcfg),
    ("app", ops_app),
]

# 手工修点表（预览检查后维护）：{"<id>": {"big": {"add": [(x,y)...], "del": [...]},
#                                          "small": {...}}}
# 自动阈值化偶发的断线/毛刺在此逐点修正，保持脚本可复现。
PATCHES = {}


# ==================== 渲染 ====================

def render_ops(ops, size):
    """设计空间（64）图元等比缩放到 size 后光栅化"""
    g = Grid(size)
    s = size / DESIGN
    min_w = MIN_STROKE_SMALL if size < DESIGN else 0.0
    for item in ops:
        func, args = item[0], item[1]
        name = func.__name__
        if name in ("disc",):
            cx, cy, r = args[0] * s, args[1] * s, args[2] * s
            mode = args[3] if len(args) > 3 else 1
            disc(g, cx, cy, r, mode)
        elif name == "ring":
            cx, cy, r, w = args[0] * s, args[1] * s, args[2] * s, max(args[3] * s, min_w)
            mode = args[4] if len(args) > 4 else 1
            ring(g, cx, cy, r, w, mode)
        elif name == "capsule":
            x0, y0, x1, y1 = args[0] * s, args[1] * s, args[2] * s, args[3] * s
            w = max(args[4] * s, min_w)
            mode = args[5] if len(args) > 5 else 1
            capsule(g, x0, y0, x1, y1, w, mode)
        elif name == "poly":
            pts = tuple((p[0] * s, p[1] * s) for p in args[0])
            w = max(args[1] * s, min_w)
            mode = args[2] if len(args) > 2 else 1
            poly(g, pts, w, mode)
        elif name == "arc":
            cx, cy, r = args[0] * s, args[1] * s, args[2] * s
            w = max(args[5] * s, min_w)
            mode = args[6] if len(args) > 6 else 1
            arc(g, cx, cy, r, args[3], args[4], w, mode)
        elif name == "ellipse_stroke":
            cx, cy, rx, ry = args[0] * s, args[1] * s, args[2] * s, args[3] * s
            w = max(args[4] * s, min_w)
            mode = args[5] if len(args) > 5 else 1
            ellipse_stroke(g, cx, cy, rx, ry, w, mode)
        elif name == "rrect":
            x0, y0, x1, y1, r = (args[0] * s, args[1] * s, args[2] * s,
                                 args[3] * s, args[4] * s)
            mode = args[5] if len(args) > 5 else 1
            rrect(g, x0, y0, x1, y1, r, mode)
        elif name == "rrect_stroke":
            x0, y0, x1, y1, r = (args[0] * s, args[1] * s, args[2] * s,
                                 args[3] * s, args[4] * s)
            w = max(args[5] * s, min_w)
            mode = args[6] if len(args) > 6 else 1
            rrect_stroke(g, x0, y0, x1, y1, r, w, mode)
        else:
            raise ValueError("unknown op " + name)
    cv = g.downsample()
    return cv


def apply_patches(cv, icon_id, size_key):
    p = PATCHES.get(icon_id, {}).get(size_key)
    if not p:
        return cv
    for x, y in p.get("add", []):
        cv[y][x] = 1
    for x, y in p.get("del", []):
        cv[y][x] = 0
    return cv


def render_icon(ops, icon_id, size):
    size_key = "big" if size == BIG else "small"
    cv = render_ops(ops, size)
    return apply_patches(cv, icon_id, size_key)


# ==================== WiFi 状态图标（20×20 设计空间，独立定义） ====================

def render_wifi(size=20, off=False):
    g = Grid(size)
    s = size / 20.0

    def sp(v):
        return v * s

    def sw(v):
        return max(v * s, 1.6)  # 20px 空间细笔画，最小 1.6px

    disc(g, sp(10), sp(17), sp(2.2))                       # 底部圆点
    for r in (5.0, 9.0, 13.0):                              # 三层信号弧（向上）
        arc(g, sp(10), sp(17), sp(r), 225, 315, sw(2.4))
    if off:
        capsule(g, sp(4), sp(3.5), sp(17.5), sp(19), sw(2.4))  # 斜杠（断开）
    return g.downsample()


# ==================== 进度点行（滑动排布指示器） ====================

DOTS_N = 12
DOTS_PITCH = 10
DOT_D = 4          # 点直径
DOTS_W = (DOTS_N - 1) * DOTS_PITCH + DOT_D   # 114
DOTS_H = DOT_D


def render_dots():
    """12 个圆点（当前项由页面里的胶囊对象覆盖，见 menu_page.cc）。
    点行是 114×4 非正方形画布，采样网格手工实现（同 4×4 超采样 + 0.5 阈值）。"""
    n_w = DOTS_W * SS
    n_h = DOTS_H * SS
    buf = bytearray(n_w * n_h)
    for i in range(DOTS_N):
        cx = 2 + i * DOTS_PITCH   # 点中心 x
        # 4×4 圆角方块点（r=2 圆盘经 0.5 阈值会收成 2×2，与 4px 高胶囊不齐）
        x0, y0, x1, y1, r = cx - 2.0, 0.0, cx + 2.0, 4.0, 1.8
        corners = ((x0 + r, y0 + r), (x1 - r, y0 + r), (x0 + r, y1 - r), (x1 - r, y1 - r))
        for sy in range(n_h):
            py = (sy + 0.5) / SS
            for sx in range(max(0, int(x0 * SS)), min(n_w, int(x1 * SS) + 1)):
                px = (sx + 0.5) / SS
                hit = ((x0 <= px <= x1 and y0 + r <= py <= y1 - r) or
                       (y0 <= py <= y1 and x0 + r <= px <= x1 - r))
                if not hit:
                    for ccx, ccy in corners:
                        dx, dy = px - ccx, py - ccy
                        if dx * dx + dy * dy <= r * r:
                            hit = True
                            break
                if hit:
                    buf[sy * n_w + sx] = 1
    cv = []
    for y in range(DOTS_H):
        row = []
        for x in range(DOTS_W):
            cnt = 0
            for dy in range(SS):
                for dx in range(SS):
                    cnt += buf[(y * SS + dy) * n_w + x * SS + dx]
            row.append(1 if cnt >= THRESH else 0)
        cv.append(row)
    return cv


# ==================== 主页 b2 图标状态行（工单 43；20×20 A8 白图标） ====================
# 与主菜单图标同纪律：圆润、粗笔画（20px 空间 ≥1.5px）、少锯齿（4×4 超采样 +
# 0.5 阈值）。A8 掩模经 image_recolor 着白色（黑底状态行）。
# 资产文件 assets/icons/ui_img_status_icons.c（10 符号）：
#   wifi / wifi_low / wifi_off        —— 常驻 WiFi 三态（off/low/good）
#   batt_full / batt_med / batt_low / batt_charging —— 常驻电池（充电=闪电）
#   rec / webcfg / pomo               —— 条件图标（录音机/Web 服务/番茄钟运行中）

def render_wifi_status(size=20, low=False, off=False):
    """WiFi 三态：满格三层弧 / 弱信号仅内弧 / 断开加斜杠（20×20 设计空间）"""
    g = Grid(size)
    s = size / 20.0

    def sp(v):
        return v * s

    def sw(v):
        return max(v * s, 1.6)

    disc(g, sp(10), sp(17), sp(2.2))                       # 底部圆点
    radii = (5.0, 9.0, 13.0) if not low else (5.0,)        # 弱信号只留最内弧
    for r in radii:
        arc(g, sp(10), sp(17), sp(r), 225, 315, sw(2.4))
    if off:
        capsule(g, sp(4), sp(3.5), sp(17.5), sp(19), sw(2.4))  # 斜杠（断开）
    return g.downsample()


def render_battery(size=20, fill=2, charging=False):
    """电池四态（20px 1-bit 可读性优先方案）：实心圆角主体 + 正极凸点，
    **电量 = 主体长度**（full 满长 / med 2 段 / low 1 段——外框+内条方案在
    20px 阈值化后间隙必粘连，废弃）；charging = 满长主体 + 黑色闪电镂空
    （白体黑闪电对比最强，与 PageChrome 充电语义一致）。"""
    g = Grid(size)
    s = size / 20.0

    def sp(v):
        return v * s

    x1 = {2: 15.5, 1: 11.4, 0: 7.4}[fill]                    # 电量 = 主体长度
    rrect(g, sp(2), sp(5), sp(x1), sp(15), sp(2.2))           # 实心主体
    nub0 = min(x1 + 0.7, 17.0)                               # 凸点贴主体右缘（低电量不脱节）
    rrect(g, sp(nub0), sp(8.2), sp(nub0 + 2.0), sp(11.8), sp(0.9))
    if charging:
        poly(g, ((sp(11.2), sp(6.4)), (sp(7.6), sp(10.6)),
                 (sp(10.2), sp(10.6)), (sp(8.2), sp(13.6))), sp(2.2), -1)  # 闪电镂空
    return g.downsample()


def render_web_service(size=20):
    """Web 配置服务运行中：中心点 + 左右对称双弧（信号广播意象；
    与 WiFi 的上弧扇形明确区分）"""
    g = Grid(size)
    s = size / 20.0

    def sp(v):
        return v * s

    def sw(v):
        return max(v * s, 1.5)

    disc(g, sp(10), sp(10), sp(2.4))
    for r in (5.6, 8.8):
        arc(g, sp(10), sp(10), sp(r), -42, 42, sw(2.0))     # 右弧
        arc(g, sp(10), sp(10), sp(r), 138, 222, sw(2.0))    # 左弧
    return g.downsample()


def render_timer_run(size=20):
    """番茄钟运行中：秒表圆环 + 指针 + 顶部按钮（菜单 pomodoro 图标的 20px 简化，
    同一造型语言）"""
    g = Grid(size)
    s = size / 20.0

    def sp(v):
        return v * s

    def sw(v):
        return max(v * s, 1.5)

    ring(g, sp(10), sp(11.2), sp(6.8), sw(2.0))
    capsule(g, sp(10), sp(11.2), sp(10), sp(7.2), sw(1.6))    # 分针（上）
    capsule(g, sp(10), sp(11.2), sp(13.0), sp(12.6), sw(1.6)) # 时针（右下）
    capsule(g, sp(7.8), sp(2.4), sp(12.2), sp(2.4), sw(1.8))  # 顶部按钮
    return g.downsample()


# ==================== 资产输出 ====================

def emit_a8(sym, cv, comment):
    """A8（alpha 掩模）C 数组 + lv_image_dsc_t"""
    h = len(cv)
    w = len(cv[0])
    data = bytearray()
    for y in range(h):
        for x in range(w):
            data.append(0xFF if cv[y][x] else 0x00)
    lines = [
        f"/* {comment}",
        " * 自动生成的 LVGL 图片数组（工单 35，勿手改）。",
        " * 重新生成：python scripts/generate_menu_icons.py",
        " * A8 = 1 字节/像素 alpha 掩模（二值 0/255），渲染色由 image_recolor",
        " * 样式决定（菜单卡选中反白 → 黑图标，常态 → 白图标）。 */",
        '#include "lvgl.h"',
        "",
        "#ifndef LV_ATTRIBUTE_MEM_ALIGN",
        "#define LV_ATTRIBUTE_MEM_ALIGN",
        "#endif",
        "",
        f"const LV_ATTRIBUTE_MEM_ALIGN uint8_t {sym}_map[] = {{",
    ]
    for y in range(h):
        row = data[y * w:(y + 1) * w]
        lines.append("  " + ",".join(f"0x{b:02x}" for b in row) + ",")
    lines += [
        "};",
        "",
        f"const lv_image_dsc_t {sym} = {{",
        "  .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "  .header.cf = LV_COLOR_FORMAT_A8,",
        f"  .header.w = {w},",
        f"  .header.h = {h},",
        f"  .header.stride = {w},",
        f"  .data_size = {len(data)},",
        f"  .data = {sym}_map,",
        "};",
        "",
    ]
    return "\n".join(lines)


def emit_rgb565(sym, cv, comment):
    """RGB565 白/黑 C 数组（进度点行等静态图）"""
    h = len(cv)
    w = len(cv[0])
    data = bytearray()
    for y in range(h):
        for x in range(w):
            v = 0xFFFF if cv[y][x] else 0x0000
            data += struct.pack("<H", v)
    lines = [
        f"/* {comment}",
        " * 自动生成的 LVGL 图片数组（工单 35，勿手改）。",
        " * 重新生成：python scripts/generate_menu_icons.py */",
        '#include "lvgl.h"',
        "",
        "#ifndef LV_ATTRIBUTE_MEM_ALIGN",
        "#define LV_ATTRIBUTE_MEM_ALIGN",
        "#endif",
        "",
        f"const LV_ATTRIBUTE_MEM_ALIGN uint8_t {sym}_map[] = {{",
    ]
    row_bytes = w * 2
    for y in range(h):
        row = data[y * row_bytes:(y + 1) * row_bytes]
        lines.append("  " + ",".join(f"0x{b:02x}" for b in row) + ",")
    lines += [
        "};",
        "",
        f"const lv_image_dsc_t {sym} = {{",
        "  .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "  .header.cf = LV_COLOR_FORMAT_RGB565,",
        f"  .header.w = {w},",
        f"  .header.h = {h},",
        f"  .header.stride = {row_bytes},",
        f"  .data_size = {len(data)},",
        f"  .data = {sym}_map,",
        "};",
        "",
    ]
    return "\n".join(lines)


def write_png(path, cv, zoom=1):
    """灰度 PNG（白=255 黑=0；zoom=最近邻放大，预览用）"""
    h, w = len(cv), len(cv[0])
    raw = bytearray()
    for y in range(h * zoom):
        raw.append(0)  # filter none
        for x in range(w * zoom):
            raw.append(255 if cv[y // zoom][x // zoom] else 0)

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w * zoom, h * zoom, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def write_contact_sheet(path, renders, zoom=4, cols=7):
    """画廊联络表：每行 cols 个图标（大在前小在后按单元排列），带 1px 分隔"""
    # 单元 = big(64) 与 small(32) 并排 + 间隔 → 96+12=108 宽、64 高
    cell_w = BIG + SMALL + 12
    cell_h = BIG + 4
    gap = 4
    rows = (len(renders) + cols - 1) // cols
    sheet_w = cols * cell_w + (cols + 1) * gap
    sheet_h = rows * cell_h + (rows + 1) * gap
    sheet = [[0] * sheet_w for _ in range(sheet_h)]
    for idx, (name, big, small) in enumerate(renders):
        r, c = divmod(idx, cols)
        ox = gap + c * (cell_w + gap)
        oy = gap + r * (cell_h + gap)
        for y in range(BIG):
            for x in range(BIG):
                sheet[oy + y][ox + x] = big[y][x]
        for y in range(SMALL):
            for x in range(SMALL):
                sheet[oy + y][ox + BIG + 12 + x] = small[y][x]
    # zoom 倍最近邻放大输出
    write_png(path, sheet, zoom)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview", metavar="DIR", help="输出每图标预览 PNG（8× 放大）")
    ap.add_argument("--contact-sheet", metavar="PNG", help="输出大小两套画廊联络表（4× 放大）")
    args = ap.parse_args()

    os.makedirs(OUT_DIR, exist_ok=True)

    renders = []
    total_bytes = 0
    for name, ops_fn in ICONS:
        big = render_icon(ops_fn("big"), name, BIG)
        small = render_icon(ops_fn("small"), name, SMALL)
        renders.append((name, big, small))
        comment = f"主菜单图标：{name}（大 64×64 滑动排布 / 小 32×32 网格排布）。"
        src = emit_a8(f"ui_img_menu_{name}_big", big, comment)
        src_small = emit_a8(f"ui_img_menu_{name}_small", small, comment)
        # 大小两尺寸合并到同一 .c（各自带 include/宏保护，重复无害）
        path = os.path.join(OUT_DIR, f"ui_img_menu_{name}.c")
        with open(path, "w", encoding="utf-8") as f:
            f.write(src)
            f.write("\n")
            f.write(src_small)
        total_bytes += BIG * BIG + SMALL * SMALL
        print(f"  {path}  (big {BIG}x{BIG} + small {SMALL}x{SMALL})")

    # WiFi 状态图标（on/off 同一文件）
    wifi_on = render_wifi(off=False)
    wifi_off = render_wifi(off=True)
    path = os.path.join(OUT_DIR, "ui_img_menu_wifi.c")
    with open(path, "w", encoding="utf-8") as f:
        f.write(emit_a8("ui_img_menu_wifi", wifi_on, "状态栏 WiFi 图标（已连接）。"))
        f.write("\n")
        f.write(emit_a8("ui_img_menu_wifi_off", wifi_off, "状态栏 WiFi 图标（未连接，斜杠）。"))
    total_bytes += 2 * 20 * 20
    print(f"  {path}  (wifi on/off 20x20)")

    # 主页 b2 图标状态行（工单 43）：20×20 A8 ×10 符号单文件
    status_renders = [
        ("ui_img_status_wifi", render_wifi_status(), "主页状态行：WiFi 已连接（满格三层弧）。"),
        ("ui_img_status_wifi_low", render_wifi_status(low=True), "主页状态行：WiFi 弱信号（仅内弧）。"),
        ("ui_img_status_wifi_off", render_wifi_status(off=True), "主页状态行：WiFi 断开（斜杠）。"),
        ("ui_img_status_batt_full", render_battery(fill=2), "主页状态行：电池满档（≥70%）。"),
        ("ui_img_status_batt_med", render_battery(fill=1), "主页状态行：电池中档（40..69%）。"),
        ("ui_img_status_batt_low", render_battery(fill=0), "主页状态行：电池低档（<40%）。"),
        ("ui_img_status_batt_charging", render_battery(charging=True), "主页状态行：电池充电中（闪电）。"),
        ("ui_img_status_rec", render_ops(ops_recorder("small"), 20),
         "主页状态行：录音机运行中（麦克风，菜单图标同源造型 20px）。"),
        ("ui_img_status_webcfg", render_web_service(), "主页状态行：Web 配置服务运行中（广播弧）。"),
        ("ui_img_status_pomo", render_timer_run(), "主页状态行：番茄钟运行中（秒表）。"),
    ]
    path = os.path.join(OUT_DIR, "ui_img_status_icons.c")
    with open(path, "w", encoding="utf-8") as f:
        first = True
        for sym, cv, comment in status_renders:
            if not first:
                f.write("\n")
            first = False
            f.write(emit_a8(sym, cv, comment))
    total_bytes += len(status_renders) * 20 * 20
    print(f"  {path}  (status row x{len(status_renders)} 20x20)")

    # 进度点行
    dots = render_dots()
    path = os.path.join(OUT_DIR, "ui_img_menu_dots.c")
    with open(path, "w", encoding="utf-8") as f:
        f.write(emit_rgb565("ui_img_menu_dots", dots,
                            "滑动排布进度点行（12 点，节距 10px；当前项胶囊由页面绘制）。"))
    total_bytes += DOTS_W * DOTS_H * 2
    print(f"  {path}  ({DOTS_W}x{DOTS_H} RGB565)")

    print(f"A8/RGB565 资产合计 ≈ {total_bytes / 1024:.1f} KB flash")

    if args.preview:
        os.makedirs(args.preview, exist_ok=True)
        for name, big, small in renders:
            write_png(os.path.join(args.preview, f"{name}_big.png"), big, 8)
            write_png(os.path.join(args.preview, f"{name}_small.png"), small, 16)
        write_png(os.path.join(args.preview, "wifi_on.png"), wifi_on, 16)
        write_png(os.path.join(args.preview, "wifi_off.png"), wifi_off, 16)
        write_png(os.path.join(args.preview, "dots.png"), dots, 16)
        # 主页状态行图标（工单 43）：20×20 放大 16 倍预览
        for sym, cv, _comment in status_renders:
            write_png(os.path.join(args.preview, sym + ".png"), cv, 16)
        print(f"预览 PNG 已写出：{args.preview}")

    if args.contact_sheet:
        os.makedirs(os.path.dirname(os.path.abspath(args.contact_sheet)), exist_ok=True)
        write_contact_sheet(args.contact_sheet, renders)
        print(f"画廊联络表已写出：{args.contact_sheet}")


if __name__ == "__main__":
    main()


