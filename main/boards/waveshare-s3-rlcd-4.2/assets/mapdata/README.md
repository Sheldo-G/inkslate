# 世界地图源数据（公有领域）

世界时钟 App（工单 11）的点阵地图资产由此目录的两个 Natural Earth shapefile
离线生成（`scripts/generate_world_map.py` → `assets/map/ui_img_world_map.c`）。

| 文件 | 图层 | 版本 | 下载地址 |
|---|---|---|---|
| ne_110m_land.zip | 陆地（1:110m） | 4.1.0 | https://naturalearth.s3.amazonaws.com/110m_physical/ne_110m_land.zip |
| ne_110m_lakes.zip | 湖泊（1:110m） | 5.0.0 | https://naturalearth.s3.amazonaws.com/110m_physical/ne_110m_lakes.zip |

**许可**：Natural Earth 数据为 **Public Domain**（公有领域），官方声明：
"The publicly available data on the Natural Earth website ... is in the public
domain. ... There are no restrictions on use."（https://www.naturalearthdata.com/about/terms-of-use/）
地图轮廓本身是自然地理事实，不受版权保护；本仓库只重分发轮廓数据并自写
栅格化脚本，符合 spec"公有领域素材离线生成，不进 GPL 代码"约束。

入库原因：生成脚本要求离线可复现（国内网络访问 naturalearthdata.com 不稳定，
S3 直连可用，见工单 11 Comments 记录）。zip 原样入库（合计 <100KB）。
