#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""check_media.py —— RLCD-4.2 设备媒体文件预检/修复工具（工单 38+39）。

对任意文件夹里的音频/图片文件做"设备可播/可显"鉴定，输出逐文件判定行 +
格式细节 + 不可用原因；--fix 把可救的文件转成设备支持的格式；--make-good
生成已知良好测试文件集（拷卡对照复测用）。

设备支持矩阵（依据 2026-12 代码与组件文档实证，详见 docs/USER_MANUAL.md §6）：
  音频（/sdcard/music：.mp3/.wav；/sdcard/white-noise：.mp3）
    MP3 : MPEG1/2/2.5 Layer III，CBR/VBR，8-48kHz，单声道/立体声/联合立体声
          ID3v2（含封面 APIC）/ID3v1 标签设备自动跳过
    WAV : RIFF PCM16（16-bit 整数），1-2 声道，任意采样率（设备重采样到 24k）
  图片（/sdcard/pic：.jpg/.jpeg，单文件 ≤4MB）
    JPEG: 仅 Baseline（SOF0）+ 8-bit 精度 + 1/3 分量（灰度/YCbCr 彩色）
          —— esp_new_jpeg v0.6.1 官方 FAQ："only support decoding baseline JPEG"
          Progressive(SOF2)/CMYK/12-bit/无损/算术编码均不支持
    改名 .jpg 的 HEIC/AVIF/PNG/WebP/BMP/GIF 一律不能显示（按魔数识别真实格式）

用法：
  python scripts/check_media.py <文件或目录>...          # 鉴定（目录递归）
  python scripts/check_media.py <目录> --fix <输出目录>  # 修复可救文件到输出目录
  python scripts/check_media.py --make-good <输出目录>   # 生成已知良好测试文件集
  加 --json 输出机器可读结果。退出码：0=全部可用，1=存在不可用文件。

依赖：仅标准库（鉴定/MP3 去标签/WAV 转 PCM16）；--fix 图片转换需 Pillow
（可选，缺失时打印安装指引）。MP3 头解析为纯手写（不依赖 mutagen）。
"""

import argparse
import json
import math
import os
import struct
import sys
import wave

# ---------------- MP3 解析（纯手写） ----------------

# 码率表：[(vb, lb)] -> 16 项；vb: 3=MPEG1 2=MPEG2 0=MPEG2.5；lb: 3=L1 2=L2 1=L3
_BR = {
    (3, 3): [0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0],
    (3, 2): [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0],
    (3, 1): [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0],
    (2, 3): [0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0],
    (2, 2): [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0],
    (2, 1): [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0],
    (0, 3): [0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0],
    (0, 2): [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0],
    (0, 1): [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0],
}
_SR = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}
_VER = {3: "MPEG1", 2: "MPEG2", 0: "MPEG2.5"}
_SPL = {(3, 1): 1152, (2, 1): 576, (0, 1): 576}  # Layer III 每帧样本数


def _frame_len(vb, lb, kbps, sr, pad):
    if lb == 3:
        return (12000 * kbps // sr + pad) * 4
    if vb == 3:
        return 144000 * kbps // sr + pad
    return 72000 * kbps // sr + pad


def _find_frame(data, off):
    """扫描第一个合法帧头（用下一帧位置二次验证），返回 (offset, 头字段 dict)。"""
    i, n = off, len(data)
    while i + 4 <= n:
        if data[i] != 0xFF or (data[i + 1] & 0xE0) != 0xE0:
            i += 1
            continue
        b1, b2, b3 = data[i + 1], data[i + 2], data[i + 3]
        vb, lb = (b1 >> 3) & 3, (b1 >> 1) & 3
        bri, sri, pad = (b2 >> 4) & 0xF, (b2 >> 2) & 3, (b2 >> 1) & 1
        chan = (b3 >> 6) & 3
        if vb == 1 or lb == 0 or sri == 3:
            i += 1
            continue
        if bri == 15:
            i += 1
            continue
        if bri == 0:  # free 码率：帧长无法从头推出，标记但不再验证
            return i, {"vb": vb, "lb": lb, "kbps": 0, "sr": _SR[vb][sri],
                       "chan": chan, "flen": 0, "free": True}
        kbps = _BR[(vb, lb)][bri]
        sr = _SR[vb][sri]
        flen = _frame_len(vb, lb, kbps, sr, pad)
        nxt = i + flen
        if nxt + 2 <= n:
            if data[nxt] == 0xFF and (data[nxt + 1] & 0xE0) == 0xE0:
                return i, {"vb": vb, "lb": lb, "kbps": kbps, "sr": sr,
                           "chan": chan, "flen": flen, "free": False}
        elif nxt >= n:
            return i, {"vb": vb, "lb": lb, "kbps": kbps, "sr": sr,
                       "chan": chan, "flen": flen, "free": False}
        i += 1
    return None, None


def _id3v2_info(data):
    """返回 (总字节数含头, 描述, 帧名列表) 或 (0, None, [])。"""
    if data[:3] != b"ID3" or len(data) < 10:
        return 0, None, []
    ver = data[3]
    size = ((data[6] & 0x7F) << 21) | ((data[7] & 0x7F) << 14) | \
           ((data[8] & 0x7F) << 7) | (data[9] & 0x7F)
    if size == 0:  # v2.3 也可能是大端编码
        size = struct.unpack(">I", data[6:10])[0]
    total = 10 + size + (10 if data[5] & 0x10 else 0)
    frames, p = [], 10
    while p + 10 <= min(total, len(data)):
        fid = data[p:p + 4]
        if fid[0:1] == b"\x00" or not all(65 <= c <= 90 or 48 <= c <= 57 for c in fid):
            break
        if ver == 4:
            flen = ((data[p + 4] & 0x7F) << 21) | ((data[p + 5] & 0x7F) << 14) | \
                   ((data[p + 6] & 0x7F) << 7) | (data[p + 7] & 0x7F)
        else:
            flen = struct.unpack(">I", data[p + 4:p + 8])[0]
        frames.append(fid.decode("latin1"))
        if flen <= 0:
            break
        p += 10 + flen
    return total, f"ID3v2.{ver} {total // 1024}KB" + ("（含 APIC 封面）" if "APIC" in frames else ""), frames


def analyze_mp3(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        head = f.read(min(size, 2 << 20))
        f.seek(-min(size, 512), os.SEEK_END)
        tail = f.read()
    r = {"kind": "mp3", "size": size, "details": [], "fixable": False}
    off = 0
    tag_total, tag_desc, frames = _id3v2_info(head)
    if tag_desc:
        off = tag_total
        r["details"].append(tag_desc + " 标签")
    has_v1 = tail[-128:-125] == b"TAG"
    if has_v1:
        r["details"].append("ID3v1 尾标签")
    fi, hdr = _find_frame(head, off)
    if hdr is None:
        r["ok"] = False
        r["reason"] = "找不到 MPEG 帧同步（文件损坏或扩展名伪装）"
        return r
    layer = 4 - hdr["lb"]
    ver = _VER[hdr["vb"]]
    chan = ["stereo", "joint-stereo", "dual-channel", "mono"][hdr["chan"]]
    if layer != 3:
        r["ok"] = False
        r["reason"] = f"{ver} Layer {layer}——设备仅支持 Layer III（MP3），--fix 无法转码，见 ffmpeg 指引"
        r["details"].insert(0, f"{ver} Layer {layer}, {hdr['sr']}Hz, {chan}")
        return r
    if hdr.get("free"):
        r["ok"] = False
        r["reason"] = "free 码率格式不支持（重新编码为 CBR/VBR 即可）"
        return r
    # VBR 头（Xing/Info/VBRI）与全文件码率直方图
    side = (32 if hdr["chan"] != 3 else 17) if hdr["vb"] == 3 else (17 if hdr["chan"] != 3 else 9)
    probe = head[fi + 4 + side: fi + 4 + side + 64]
    vbr_tag, tag_frames = None, 0
    for t in (b"Xing", b"Info", b"VBRI"):
        k = probe.find(t)
        if k >= 0:
            if t == b"VBRI":
                vbr_tag, tag_frames = "VBRI(VBR)", struct.unpack(">I", probe[k + 14:k + 18])[0]
            else:
                flags = struct.unpack(">I", probe[k + 4:k + 8])[0]
                tag_frames = struct.unpack(">I", probe[k + 8:k + 12])[0] if flags & 1 else 0
                vbr_tag = "Info(CBR 头)" if t == b"Info" else "Xing(VBR)"
            break
    rates, i, cnt = {}, fi, 0
    while i + 4 <= len(head) and cnt < 400000:
        if head[i] != 0xFF or (head[i + 1] & 0xE0) != 0xE0:
            break
        b1, b2 = head[i + 1], head[i + 2]
        vb2, lb2 = (b1 >> 3) & 3, (b1 >> 1) & 3
        bri2, sri2, pad2 = (b2 >> 4) & 0xF, (b2 >> 2) & 3, (b2 >> 1) & 1
        if vb2 == 1 or lb2 != 1 or bri2 in (0, 15) or sri2 == 3:
            break
        k2 = _BR[(vb2, lb2)][bri2]
        rates[k2] = rates.get(k2, 0) + 1
        fl = _frame_len(vb2, lb2, k2, _SR[vb2][sri2], pad2)
        if fl <= 0:
            break
        i += fl
        cnt += 1
    mode = vbr_tag or ("VBR（无 Xing/VBRI 头，多码率帧）" if len(rates) > 1 else "CBR")
    dur = None
    if tag_frames:
        dur = tag_frames * _SPL.get((hdr["vb"], hdr["lb"]), 1152) / hdr["sr"]
    elif len(rates) <= 1 and hdr["kbps"]:  # CBR：文件大小 ÷ 码率
        audio_bytes = max(0, size - fi - (128 if has_v1 else 0))
        dur = audio_bytes * 8 / (hdr["kbps"] * 1000)
    r["ok"] = True
    r["reason"] = "可播"
    d = f"{ver} Layer III, {hdr['kbps']}kbps {mode}, {hdr['sr'] / 1000:g}kHz, {chan}"
    if dur:
        d += f", 约 {int(dur // 60)}:{int(dur % 60):02d}"
    r["details"].insert(0, d)
    if cnt:
        r["details"].append(f"帧走查 {cnt} 帧（码率档 {sorted(rates)}）")
    if tag_total or has_v1:
        r["details"].append("标签设备端自动跳过，不影响播放")
    r["fixable"] = bool(tag_total or has_v1)  # --fix 可做去标签瘦身（非必需）
    return r


def analyze_wav(path):
    size = os.path.getsize(path)
    r = {"kind": "wav", "size": size, "details": [], "fixable": False}
    try:
        with wave.open(path, "rb") as w:
            ch, sr, sw, nf = (w.getnchannels(), w.getframerate(),
                              w.getsampwidth(), w.getnframes())
    except wave.Error as e:
        r["ok"], r["reason"] = False, f"RIFF/WAVE 解析失败：{e}（非 PCM 编码如 ADPCM 或文件损坏）"
        return r
    except Exception as e:  # noqa: BLE001
        r["ok"], r["reason"] = False, f"无法读取：{e}"
        return r
    bits = sw * 8
    dur = nf / sr if sr else 0
    r["details"].append(f"PCM {bits}-bit, {sr / 1000:g}kHz, {ch}ch, 约 {int(dur // 60)}:{int(dur % 60):02d}")
    if bits == 16 and 1 <= ch <= 2:
        r["ok"], r["reason"] = True, "可播"
    else:
        why = []
        if bits != 16:
            why.append(f"{bits}-bit 非 PCM16")
        if ch > 2:
            why.append(f"{ch} 声道超 2ch")
        r["ok"] = False
        r["reason"] = "、".join(why) + "——设备跳过该曲；--fix 可转 PCM16"
        r["fixable"] = True
    return r


# ---------------- JPEG / 图片解析（纯手写段走查） ----------------

_SOF_SKIP = {0xC4, 0xC8, 0xCC}  # DHT / JPG 扩展 / DAC


def _probe_jpeg(data):
    """与设备端 PicProbeJpeg（pics_model.cc）同规则。返回 dict。"""
    if len(data) < 2:
        return {"flavor": "truncated"}
    if data[0] != 0xFF or data[1] != 0xD8:
        if len(data) >= 12 and data[4:8] == b"ftyp":
            brand = data[8:12].decode("latin1", "replace")
            return {"flavor": "isobmff", "brand": brand}
        if data[:8] == b"\x89PNG\r\n\x1a\n":
            return {"flavor": "png"}
        if data[:4] == b"RIFF" and data[8:12] == b"WEBP":
            return {"flavor": "webp"}
        if data[:2] == b"BM" or data[:4] in (b"GIF8",):
            return {"flavor": "bmpgif"}
        return {"flavor": "unknown"}
    i = 2
    while i + 1 < len(data):
        if data[i] != 0xFF:
            i += 1
            continue
        m = data[i + 1]
        if m == 0xFF or m == 0x01 or m == 0xD8 or 0xD0 <= m <= 0xD9:
            i += 2
            continue
        if i + 4 > len(data):
            return {"flavor": "truncated"}
        seg = struct.unpack(">H", data[i + 2:i + 4])[0]
        if m in (0xDA, 0xD9):
            return {"flavor": "truncated"}
        if 0xC0 <= m <= 0xCF and m not in _SOF_SKIP:
            if seg < 8 or i + 10 > len(data):
                return {"flavor": "truncated"}
            out = {"flavor": "sof", "marker": m, "precision": data[i + 4],
                   "height": struct.unpack(">H", data[i + 5:i + 7])[0],
                   "width": struct.unpack(">H", data[i + 7:i + 9])[0],
                   "components": data[i + 9]}
            if m == 0xC2:
                out["flavor"] = "progressive"
            elif m != 0xC0:
                out["flavor"] = "unsupported_sof"
            elif out["precision"] != 8:
                out["flavor"] = "unsupported_depth"
            elif out["components"] not in (1, 3):
                out["flavor"] = "unsupported_components"
            else:
                out["flavor"] = "baseline"
            return out
        if seg < 2:
            return {"flavor": "truncated"}
        i += 2 + seg
    return {"flavor": "truncated"}


def analyze_image(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        head = f.read(min(size, 1 << 20))
    r = {"kind": "image", "size": size, "details": [], "fixable": False}
    p = _probe_jpeg(head)
    flav = p["flavor"]
    if flav == "sof":  # 兜底（_probe_jpeg 已细分）
        flav = "unsupported_sof"
    if flav in ("isobmff", "png", "webp", "bmpgif", "unknown"):
        names = {"isobmff": f"HEIC/AVIF（ftyp {p.get('brand', '?')}）", "png": "PNG",
                 "webp": "WebP", "bmpgif": "BMP/GIF", "unknown": "未知格式"}
        r["ok"] = False
        r["reason"] = f"不是 JPEG——实为 {names[flav]} 改了 .jpg 扩展名；--fix 可转 Baseline JPEG"
        r["fixable"] = flav != "unknown"
        return r
    if flav == "truncated":
        r["ok"] = False
        r["reason"] = "文件不完整/损坏（找不到 SOF 段）"
        return r
    desc = f"{p['width']}x{p['height']}, {p['precision']}-bit, {p['components']} 分量"
    r["details"].append(desc)
    if flav == "progressive":
        r["ok"] = False
        r["reason"] = "Progressive JPEG（SOF2）——设备仅支持 Baseline；--fix 可转"
        r["fixable"] = True
        return r
    if flav == "unsupported_sof":
        r["ok"] = False
        r["reason"] = f"不支持的 JPEG 变体（SOF{p['marker'] - 0xC0}：无损/算术编码等）；--fix 可转"
        r["fixable"] = True
        return r
    if flav == "unsupported_depth":
        r["ok"] = False
        r["reason"] = f"{p['precision']}-bit 精度不支持（仅 8-bit）；--fix 可转"
        r["fixable"] = True
        return r
    if flav == "unsupported_components":
        r["ok"] = False
        r["reason"] = f"{p['components']} 分量（CMYK/YCCK 类）不支持；--fix 可转"
        r["fixable"] = True
        return r
    # baseline
    if size > 4 * 1024 * 1024:
        r["ok"] = False
        r["reason"] = "超过设备 4MB 单文件上限；--fix 可重压缩"
        r["fixable"] = True
        return r
    r["ok"], r["reason"] = True, "可显（Baseline 8-bit）"
    return r


# ---------------- --fix 修复 ----------------

def fix_image(src, dst):
    """转 Baseline JPEG（8-bit，灰度/RGB）。返回 (成功, 消息)。"""
    try:
        from PIL import Image, ImageOps
    except ImportError:
        return False, "需要 Pillow：pip install pillow"
    try:
        im = Image.open(src)
        im.load()
        im = ImageOps.exif_transpose(im)  # 手机拍摄方向校正
        if im.mode not in ("L", "RGB"):   # CMYK/P/RGBA/I;16… → RGB
            im = im.convert("RGB")
        q = 90
        im.save(dst, "JPEG", quality=q, progressive=False, optimize=True)
        while os.path.getsize(dst) > 4 * 1024 * 1024 and q > 50:
            q -= 10
            im.save(dst, "JPEG", quality=q, progressive=False, optimize=True)
        return True, f"已转 Baseline JPEG（quality={q}，{os.path.getsize(dst) // 1024}KB）"
    except Exception as e:  # noqa: BLE001
        hint = ""
        with open(src, "rb") as f:
            magic = f.read(12)
        if len(magic) >= 12 and magic[4:8] == b"ftyp":
            brand = magic[8:12].decode("latin1", "replace")
            if brand.startswith(("hei", "hvc")):
                hint = "（HEIC 需 pip install pillow-heif）"
        return False, f"转换失败：{e}{hint}"


def fix_mp3_strip_tags(src, dst):
    """去掉 ID3v2 头标签 + ID3v1 尾标签（纯字节重写，不转码）。"""
    with open(src, "rb") as f:
        data = f.read()
    off = 0
    total, _, _ = _id3v2_info(data[:max(10, min(len(data), 1 << 20))])
    if total:
        off = total
    body = data[off:]
    if len(body) >= 128 and body[-128:-125] == b"TAG":
        body = body[:-128]
    with open(dst, "wb") as f:
        f.write(body)
    return True, f"已去除 ID3 标签（-{len(data) - len(body)} 字节）"


def fix_wav_to_pcm16(src, dst):
    """任意位深/声道数 WAV → PCM16 ≤2ch（采样率不动，设备端重采样）。"""
    with open(src, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        return False, "非 RIFF/WAVE"
    # 走 chunk 找 fmt/data
    i, fmt, pcm = 12, None, None
    while i + 8 <= len(data):
        cid, clen = data[i:i + 4], struct.unpack("<I", data[i + 4:i + 8])[0]
        if cid == b"fmt ":
            fmt = data[i + 8:i + 8 + clen]
        elif cid == b"data":
            pcm = data[i + 8:i + 8 + clen]
            break
        i += 8 + clen + (clen & 1)
    if not fmt or pcm is None or len(fmt) < 16:
        return False, "缺 fmt/data 段"
    afmt, ch, sr = struct.unpack("<HHI", fmt[:8])
    bits = struct.unpack("<H", fmt[14:16])[0]
    if afmt == 1 and bits == 16 and ch <= 2:
        return False, "本已是 PCM16，无需转换"
    if afmt not in (1, 3):  # 1=PCM 3=IEEE float；ADPCM 等交给 ffmpeg
        return False, f"音频格式 tag={afmt}（非 PCM/float），用 ffmpeg 转：ffmpeg -i 输入 -acodec pcm_s16le -ac 2 输出.wav"
    # 解码样本 → int32 中间层
    n = len(pcm)
    if afmt == 1 and bits == 8:
        samples = [(b - 128) * 256 for b in pcm]
    elif afmt == 1 and bits == 16:
        samples = list(struct.unpack(f"<{n // 2}h", pcm[:n // 2 * 2]))
    elif afmt == 1 and bits == 24:
        samples = [int.from_bytes(pcm[j:j + 3], "little", signed=True) >> 8
                   for j in range(0, n - 2, 3)]
    elif afmt == 1 and bits == 32:
        samples = [v >> 16 for v in struct.unpack(f"<{n // 4}i", pcm[:n // 4 * 4])]
    elif afmt == 3 and bits == 32:
        samples = [max(-32768, min(32767, int(v * 32767)))
                   for v in struct.unpack(f"<{n // 4}f", pcm[:n // 4 * 4])]
    elif afmt == 3 and bits == 64:
        samples = [max(-32768, min(32767, int(v * 32767)))
                   for v in struct.unpack(f"<{n // 8}d", pcm[:n // 8 * 8])]
    else:
        return False, f"不支持的位深 {bits}（用 ffmpeg 转）"
    # 声道折叠到 ≤2（>2ch 取前两声道，其余丢弃——音乐场景足够）
    if ch > 2:
        nframes = len(samples) // ch
        folded = []
        for f in range(nframes):
            frame = samples[f * ch:(f + 1) * ch]
            folded.append(frame[0])
            folded.append(frame[1])
        samples = folded
        ch = 2
    out_ch = ch
    with wave.open(dst, "wb") as w:
        w.setnchannels(out_ch)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(struct.pack(f"<{len(samples)}h", *samples))
    return True, f"已转 PCM16 {sr}Hz {out_ch}ch"


def do_fix(results, outdir):
    os.makedirs(outdir, exist_ok=True)
    for item in results:
        path, res = item["path"], item["result"]
        if res["ok"]:
            continue
        base = os.path.basename(path)
        stem, ext = os.path.splitext(base)
        if not res.get("fixable"):
            print(f"  [跳过] {base}：{res['reason']}")
            continue
        if res["kind"] == "image":
            dst = os.path.join(outdir, stem + ".jpg")
            okv, msg = fix_image(path, dst)
        elif res["kind"] == "wav":
            dst = os.path.join(outdir, base)
            okv, msg = fix_wav_to_pcm16(path, dst)
        elif res["kind"] == "mp3":
            dst = os.path.join(outdir, base)
            okv, msg = fix_mp3_strip_tags(path, dst)
        else:
            continue
        print(f"  [{'修复' if okv else '失败'}] {base} → {dst if okv else ''} {msg}")


# ---------------- --make-good 已知良好文件集 ----------------

def make_good(outdir, repo_root):
    music = os.path.join(outdir, "music")
    noise = os.path.join(outdir, "white-noise")
    pic = os.path.join(outdir, "pic")
    for d in (music, noise, pic):
        os.makedirs(d, exist_ok=True)

    def sine_wav(path, sr, ch, seconds, freq=440.0):
        n = int(sr * seconds)
        frames = bytearray()
        for i in range(n):
            v = int(12000 * math.sin(2 * math.pi * freq * i / sr))
            for _ in range(ch):
                frames += struct.pack("<h", v)
        with wave.open(path, "wb") as w:
            w.setnchannels(ch)
            w.setsampwidth(2)
            w.setframerate(sr)
            w.writeframes(bytes(frames))
        print(f"  [生成] {path}（PCM16 {sr}Hz {ch}ch {seconds}s {freq:.0f}Hz 正弦）")

    sine_wav(os.path.join(music, "good_16k_mono.wav"), 16000, 1, 3, 440)
    sine_wav(os.path.join(music, "good_44k_stereo.wav"), 44100, 2, 3, 880)

    # baseline JPEG：优先从 sim/fixtures 转存（工单 39 验收项），否则 Pillow 合成
    made = False
    try:
        from PIL import Image
        fixture = os.path.join(repo_root, "main", "boards", "waveshare-s3-rlcd-4.2",
                               "sim", "fixtures", "photo.jpg")
        if os.path.exists(fixture):
            im = Image.open(fixture)
            im.load()
            if im.mode not in ("L", "RGB"):
                im = im.convert("RGB")
            im.save(os.path.join(pic, "good_baseline.jpg"), "JPEG", quality=90,
                    progressive=False)
            made = True
            print(f"  [生成] {os.path.join(pic, 'good_baseline.jpg')}（源自 sim/fixtures/photo.jpg 转 Baseline）")
        else:
            im = Image.new("RGB", (640, 480))
            im.putdata([((x * 255) // 640, (y * 255) // 480, 128)
                        for y in range(480) for x in range(640)])
            im.save(os.path.join(pic, "good_baseline.jpg"), "JPEG", quality=90,
                    progressive=False)
            made = True
            print(f"  [生成] {os.path.join(pic, 'good_baseline.jpg')}（Pillow 合成渐变）")
    except ImportError:
        print("  [跳过] baseline JPEG 生成需要 Pillow：pip install pillow")
    if not made:
        pass

    # MP3：无编码器可用 → 若 ffmpeg 在 PATH 则真生成，否则写获取指引
    import shutil
    import subprocess
    mp3_note = ""
    if shutil.which("ffmpeg"):
        for d, freq in ((music, 440), (noise, 220)):
            dst = os.path.join(d, "good_44k_stereo.mp3" if d == music else "good_noise.mp3")
            subprocess.run(["ffmpeg", "-y", "-f", "lavfi",
                            "-i", f"sine=frequency={freq}:duration=5",
                            "-ac", "2", "-ar", "44100", "-b:a", "128k", dst],
                           capture_output=True, check=False)
            if os.path.exists(dst):
                print(f"  [生成] {dst}（ffmpeg MPEG1 L3 128k CBR 44.1kHz stereo）")
    else:
        mp3_note = (
            "MP3 已知良好文件（本机无 ffmpeg，请任选其一）：\n"
            "  1) ffmpeg -f lavfi -i \"sine=frequency=440:duration=5\" -ac 2 -ar 44100 -b:a 128k good.mp3\n"
            "  2) 任意 128kbps CBR 44.1kHz 立体声 MP3（与已实证可播的推流格式同画像）\n"
            "  3) 用本工具 --fix 对你的 MP3 去 ID3 标签后拷卡\n")
        print("  [提示] 未检测到 ffmpeg，MP3 良好样例以指引代替（见 README.txt）")

    with open(os.path.join(outdir, "README.txt"), "w", encoding="utf-8") as f:
        f.write(
            "已知良好测试文件集（工单 38/39）\n"
            "================================\n\n"
            "拷贝到 TF 卡（FAT32）对应目录后复测：\n"
            "  music/good_16k_mono.wav      → /sdcard/music/       音乐 App 应可播（16k 单声道重采样）\n"
            "  music/good_44k_stereo.wav    → /sdcard/music/       音乐 App 应可播（44.1k 立体声）\n"
            "  pic/good_baseline.jpg        → /sdcard/pic/         图片 App 应可显（Baseline 8-bit）\n"
            "  white-noise/good_noise.mp3   → /sdcard/white-noise/ 番茄钟白噪音应可播（若已生成）\n\n"
            + (mp3_note + "\n" if mp3_note else "") +
            "判定基线：以上文件 PC 侧 check_media.py 全部'可播/可显'；\n"
            "若设备仍不出声/不显示，则为设备侧问题（抓串口日志报工单）。\n")
    print(f"  [生成] {os.path.join(outdir, 'README.txt')}")


# ---------------- 扫描与报告 ----------------

_AUDIO_EXT = {".mp3", ".wav"}
_IMAGE_EXT = {".jpg", ".jpeg"}
_OTHER_MEDIA = {".aac", ".flac", ".ogg", ".m4a", ".wma", ".opus", ".png", ".bmp",
                ".gif", ".webp", ".heic", ".avif", ".tif", ".tiff"}


def collect(paths):
    files = []
    for p in paths:
        if os.path.isdir(p):
            for root, _, names in os.walk(p):
                for n in sorted(names):
                    files.append(os.path.join(root, n))
        elif os.path.isfile(p):
            files.append(p)
        else:
            print(f"[警告] 路径不存在：{p}")
    return files


def check_file(path):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".mp3":
        return analyze_mp3(path)
    if ext == ".wav":
        return analyze_wav(path)
    if ext in _IMAGE_EXT:
        return analyze_image(path)
    if ext in _OTHER_MEDIA:
        return {"kind": "other", "ok": False, "size": os.path.getsize(path),
                "details": [], "fixable": ext in (".png", ".webp", ".heic", ".avif", ".bmp", ".gif"),
                "reason": f"{ext} 不在设备扫描范围（音乐只认 .mp3/.wav，图片只认 .jpg/.jpeg）"
                          + ("；--fix 可转" if ext in (".png", ".webp", ".heic", ".avif", ".bmp", ".gif") else "")}
    return None


def main():
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:  # noqa: BLE001
            pass
    ap = argparse.ArgumentParser(description="RLCD-4.2 设备媒体文件预检/修复（工单 38+39）")
    ap.add_argument("paths", nargs="*", help="文件或目录（目录递归扫描）")
    ap.add_argument("--fix", metavar="OUTDIR", help="把可救文件转换到 OUTDIR")
    ap.add_argument("--make-good", metavar="OUTDIR", help="生成已知良好测试文件集")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    args = ap.parse_args()

    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if args.make_good:
        make_good(args.make_good, repo_root)
        return 0
    if not args.paths:
        ap.print_help()
        return 2

    files = collect(args.paths)
    results, bad = [], 0
    for path in files:
        res = check_file(path)
        if res is None:
            continue
        results.append({"path": path, "result": res})
        if not res["ok"]:
            bad += 1

    if args.json:
        print(json.dumps(results, ensure_ascii=False, indent=1))
    else:
        print(f"共 {len(results)} 个媒体文件，{bad} 个设备不可用\n")
        for item in results:
            path, res = item["path"], item["result"]
            verdict = {("mp3", True): "可播", ("wav", True): "可播",
                       ("image", True): "可显"}.get((res["kind"], res["ok"]),
                                                    "不可用" if not res["ok"] else "可用")
            mark = "OK " if res["ok"] else "NG "
            print(f"[{mark}{verdict}] {path}  ({res['size'] // 1024}KB)")
            print(f"      {res['reason']}")
            for d in res["details"]:
                print(f"      · {d}")
    if args.fix:
        print(f"\n--fix 修复到 {args.fix}：")
        do_fix(results, args.fix)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
