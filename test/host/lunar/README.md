# 农历/节气引擎 宿主端断言测试（工单 09）

纯 C++ 断言测试（自写断言宏，无第三方测试框架），验证
`main/lunar/` 历法模块。模块硬件无关（不依赖 ESP-IDF/外设 API），
同一份源码供设备固件与 WASM/SDL 模拟器目标使用。

## 构建与运行（Windows + MinGW g++）

```powershell
pwsh -File test/host/lunar/build_and_run.ps1
```

等价手工命令：

```powershell
g++ -std=gnu++2b -Wall -Wextra -O2 -I main `
    test/host/lunar/lunar_calendar_test.cc main/lunar/lunar_calendar.cc `
    -o build/lunar_test.exe
./build/lunar_test.exe   # 全部通过时退出码 0
```

当前结果（g++ 16.2, -O2）：`74802 checks, 0 failures => ALL PASS`，
混合单日计算（FromSolar + SolarTermOn + DisplayLabel）平均约 21 µs，
工单预算 1 ms/日，整月 42 格重绘折算 < 1 ms（宿主）。

## 测试切片

| 切片 | 内容 | 期望值来源（独立于实现，避免同义反复） |
| --- | --- | --- |
| 1 | 春节基础换算、覆盖范围外拒绝 | lunarnewyear.net CSV（CC BY 4.0，HKO 核对） |
| 2 | 1901-2099 全部春节 + 除夕归属 | 同上（199 年全覆盖） |
| 3 | 中秋（八月十五）1901-2040 | travelchinaguide/usemooncal/orientlore(HKO)/sheup 多源一致 |
| 4 | 闰月年规则：逐日扫描 199 个农历年，闰月号、闰月 29/30 天、唯一性 | CSV leap_month 列 |
| 5 | 锚点：2023 闰二月初一、2025 闰六月初一、七夕、元宵 | 当年公开发布历书事实 |
| 6 | 月名/日名/节气名及越界 | 传统命名约定（正月..腊月、初一..三十、闰X月） |
| 7 | 显示优先级：节气 > 初一/十五月名 > 农历日名；缓冲区/范围 | spec.md 需求 25 |
| 8 | 节气日期：1911/1916-2019/2020-2035 全年 24 节气 + 1901/1934/1967/1968 抽样，相邻日为负例 | 日历网/北京时间网（与 CWA 2024-25、HKO 2018 官方时刻逐项核对一致） |
| 9 | 全范围 72,657 天逐日连续性不变量（日序推进、跨月规则、闰月次序） | 结构不变量 + CSV 闰月表 |
| 10 | 性能：10 万次混合单日计算折算 < 1 ms/日 | 工单验收标准 |

期望数据在 `expected_data.inc`（生成文件），来源与许可详见
`tools/reference/README.md`。

## 数据再生成

```powershell
cd test/host/lunar/tools
python gen_data.py       # 重新计算+验证天文数据，生成 main/lunar/lunar_table.h
                         # 与 solar_terms_data.h（内置全部权威数据断言，0 errors 才写出）
python gen_test_data.py  # 从 reference/ + observed_data.py 重新生成 expected_data.inc
```

`gen_data.py` 的验证链（任一失败即退出非 0，不写出头文件）：
CSV 春节/闰月/年长 201 年全覆盖、中秋 37 年、锚点、节气硬/软数据、
官方秒级时刻 ±120s、贴近午夜事件裕量报告。开发期另与 sxtwl（寿星
天文历）做过 1901-2099 逐日全量对照：节气日期 0 差异；农历日期仅
1906-04 一个月差 1 天（历史历书/HKO 与纯 UTC+8 推算的已知分歧，
本模块从 HKO，见 tools/reference/README.md）。

## 时区约定（与权威历表一致）

- 朔日（农历月首）：1928-01-01 前按北京地方平时（UTC+7:45:40，旧历书
  惯例），此后按北京时间（UTC+8）。
- 节气时刻：现代权威历表（HKO/CWA/time163/rili）均按 UTC+8 发布，
  全范围 UTC+8。
