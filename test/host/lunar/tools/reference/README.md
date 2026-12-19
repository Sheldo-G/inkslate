# 参考数据与来源（reference data provenance）

本目录存放历法模块的**验证用**权威数据。数据均为历法/天文事实，不构成
GPL 代码引入；各来源许可与访问方式如下（访问日期 2026-12-04/05）。

## chinese-new-year-dates.csv

- 来源: https://lunarnewyear.net/data/chinese-new-year-dates.csv
- 许可: **CC BY 4.0**（数据集本身；引用: Lunar New Year (2026).
  *Chinese New Year Dates 1900–2100* [Data set]. lunarnewyear.net/calendar）
- 内容: 1900-2100 每年春节公历日期、生肖、干支、农历年总天数、闰月号。
- 可信度: 由 lunar-typescript（6tail 系列）计算，站点声明并与香港天文台
  1901-2100 公历农历对照表核对；本仓库另与博客园"历年春节日期"表、
  taiwan-database.net PDF、sxhhy.com 二十一世纪春节表交叉比对一致。
- 用途: gen_data.py 逐年验证春节/闰月/年长度（201 年全覆盖）。

## 其余观测数据（转录于 observed_data.py）

- 二十四节气时刻 2020-2035: 日历网 rili.com.cn/24jieqi/71169.html（UTC+8，秒级）
- 二十四节气时刻 1911/1916/1917/2016/2017/2019 全年及 1900-2099 任意年:
  北京时间网 time163.com/toolbox/ershisijieqi/<year>.html（UTC+8，秒级）
- 二十四节气 2024/2025: 台湾气象局日历资料表 cwa.gov.tw/Data/astronomy/2024cal.pdf、
  2025cal.pdf（官方，UTC+8，分级）
- 二十四节气 2018: 香港天文台 hko.gov.hk/tc/gts/astron2018/Solar_Term_2018.htm（官方，HKT=UTC+8）
- 节气抽样 1901/1934/1967/1968: 嘻嘻网 114.xixik.com/24jieqi/time "100年节气交接时刻表"
- 中秋节 1901-2040: travelchinaguide.com、usemooncal.com、orientlore.com（引 HKO
  2026-2036 表）、sheup.org、chinesecalendaronline.com 多源一致
  （2033 年取 9 月 8 日：四源一致；chinesecalendaronline 的 10 月 7 日为孤证，弃用）
- 闰月锚点: 2023 闰二月初一 = 03-22、2025 闰六月初一 = 07-25（当年公开发布）；
  2025 七夕 = 08-29。

## 交叉验证 oracle（开发期本地使用，不进仓库）

- sxtwl（寿星天文历 Python 包，pip 安装）: 1901-2099 全部 72657 天农历日期
  与全部节气日期逐日比对。结果: 节气 0 差异；农历仅 1906 年 4 月的 30 天
  差 1 天（见下）。
- ephem 4.2.1（BSD, ELP2000-82/VSOP87）: 朔时刻抽样比对，秒级一致。

## 已知边界: 1906 年 4 月

1906 年 4 月朔约在（北京地方平时）午夜前 8 分钟。历史历书（光绪三十二年
历）与香港天文台对照表以三月三十/四月初一 = 4 月 22/23 日计；sxtwl 及
纯 UTC+8 天文推算得 4 月 23/24 日。本模块从权威对照表（HKO）惯例，
1928 年前朔日界用北京地方平时（东经 116°25'，UTC+7:45:40），与 HKO
1901-2100 对照表一致。1906 年为 200 年范围内唯一受影响月份。

## 时区约定（与权威历表一致）

- 农历月首（朔日）: 1928-01-01 前按北京地方平时（UTC+7:45:40，旧历书
  惯例），此后按北京时间（UTC+8）。1921-1932 年间无朔落入两种日界的
  差异窗口，切换年取 1928 无可观测歧义。
- 节气时刻: 各权威现代历表（HKO/CWA/time163/rili）均按 UTC+8 发布，
  全范围使用 UTC+8。
