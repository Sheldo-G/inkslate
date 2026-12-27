# ADR-0002: webcfg 配置面加固——会话 token 闸门 / GET 掩码 / 和风 host 白名单

**Status:** accepted（2026-12-27，工单 60 Round 1；Phase S 不烧录）

## Context

ADR-0001 定的威胁基线里 **① 不受信 LAN 对端（webcfg 窗口期 + 常驻服务）在范围内**，且第 5 条明确"配置面与远控面不走风险接受"。2026-12-27 外部审计对配置面提出三条：

- **S-05**：`GET /api/config` 明文回传 `weather.api_key`——同一局域网内任何主机在服务窗口期（含手机扫码后的 10 分钟）都能读走和风 Key。
- **S-06**：`weather.api_host` 可写任意域名，设备随后把 `X-QW-Api-Key` 发到该域（自签 TLS 亦可，`esp_crt_bundle` 只保证"是某个受信 CA 签的"这条链在自定义域名下不成立时握手会失败，但攻击者可用**合法证书**的自有域名接收）→ Key 外带链。
- **S-07**：`/api/*` 零鉴权 + 无 CSRF 防护——窗口期内任意 LAN 对端可改 WiFi 凭据、改配置、触发重启。

工单 08 的原始决策是"仅局域网、无鉴权（spec 用户故事 40：10 分钟自动关闭兜底）"。本 ADR **取代**该决策（spec 用户故事 40 的"10 分钟自动关闭"语义完整保留）。

约束（不可协商项）：手机扫码零输入成本（两键屏不可能输 token）；服务窗口/空闲关闭语义不变；宿主可测（判据落在 apps 层纯函数）；不引入 TLS/账号体系（LAN 配置面，成本与形态都不匹配）。

## Decision

### 1. S-07 → 会话 token 闸门（Bearer，QR 为载体）

| 项 | 决策 | 理由 |
|---|---|---|
| 形态 | 12 位小写 hex = **48 bit 熵**，`esp_random()`（硬件 RNG）两次取样 | 12 而非 16：把扫码串锁在 **QR v3**（≤42B → 29 模块 → 画布 125px 整除得 **4px 模块**）；16 hex 会把最坏 IP（15 字符）顶到 42B 容量**边界零余量**，再长即 v4 → 3px 模块，反射屏可扫性余量变薄 |
| 暴力核算 | 48 bit ≈ 2.8e14；窗口 10 分钟内即便 200 req/s 也只能试 1.2e5 次 → 命中概率 ~4e-10 | 远低于同窗口其它攻击面，不必上更强机制 |
| 载体 | QR 内容 = 裸地址 + `?t=<token>`；页面从 `location.search` 读出后**每个** API 调用透传 | 扫码手机自动持证 = 零 UX 成本 |
| 范围 | **全部 `/api/*`**（10 个端点）单一闸门；唯一豁免 = `GET /`（内嵌静态页，零秘密） | 不做"哪些算敏感"的分类——分类会漂移，新增端点漏分类即漏防护。机械守门：`audit_contract.py` D 段解析 URI 注册表，逐个 handler 断言 `GateToken(req)` |
| 拒绝态 | HTTP **403** + `{"ok":false,"message":…,"error":"token_required"}`，**不构造任何快照、不执行任何写入** | 断言可判（selftest + 宿主）；页面据 403 提示"重新扫码" |
| 生命周期 | = 服务窗口。`Open(now, token)` 存、`Close()`/空闲 `Tick()` 超时清；重开必换新 token | 与"10 分钟无请求自动关闭"同一状态机（`WebConfigModel`），窗口语义零改动 |
| 降级默认 | token 形态非法/缺失 → 记空 token = **全拒**（服务仍可开，静态页可达） | 安全默认：坏入参不放开闸门 |
| 空闲计时 | 只有**持证**请求刷新空闲计时；403 拒绝态不刷新 | 不受信对端不能靠打 `/api/*` 把服务窗口一直续命 |
| token 出口 | QR（屏）+ 串口 `webcfg status`（本地物理接口）；**不进** MCP 回执、屏显文本行、日志 | 云端/AI 会话在 ADR-0001 基线③内；屏显文本行可被拍照/肩窥；boot.log 会归档流转 |

### 2. CSRF / Origin / Referer / Content-Type 强制栈 = **跳过**（落档理由）

票面要求把"跳过"的理由写清，避免后来者以为是漏做：

1. **CSRF 前提不成立**。CSRF 的要件是"凭据由浏览器自动随请求携带"（cookie / HTTP Basic 缓存 / TLS 客户端证书）。本设计的 token 是**页面 JS 显式拼接的 query 参数**：不存 cookie、不进 `Set-Cookie`、内嵌 HTML 里也没有 token 常量（token 只存在于扫码得到的 URL 里）。第三方站点发起的跨源简单 POST（`text/plain` 表单 / `navigator.sendBeacon` / 图片表单提交）**拿不到 token**，设备直接 403 → 攻击不成立。
2. **Origin/Referer 校验会误拒合法用户**：局域网内隐私浏览器/企业代理/部分手机浏览器在 HTTP（非 HTTPS）跨机请求上剥离或不发 Referer；Origin 在部分 WebView 里为 `null`。把可用性押在这些头的存在性上，收益为零（见 1）而故障面真实。
3. **Content-Type 强制会引入 CORS 预检**：要求 `application/json` 即令浏览器发 `OPTIONS` 预检——设备端要实现预检响应 + `Access-Control-Allow-*` 头 + URI 表加 `OPTIONS` handler，复杂度与失败面都增加，而它挡住的攻击（跨源表单伪造 JSON）已被 token 挡掉。
4. **成本/收益结论**：token 是**严格更强**的判据（有 token ≈ 用户扫过屏上的码 = 物理在场），叠加上述三项只增复杂度不增安全。
5. **复评触发**：一旦引入 cookie / HTTP Basic / 任何浏览器自动携带的凭据，或页面改为把 token 写进 `localStorage` 并跨窗口复用（= 可被 XSS 读取的持久凭据），本决策必须重开。

### 3. S-05 → GET 掩码（秘密原值不出设备）

- **秘密类 = 表驱动**：`WebConfigModel::TextKey::secret`，当前仅 `weather.api_key`；未来同类秘密项在表里加一行即自动纳入掩码 + 写回保护，端点代码零改动（避免"新秘密项忘掩码"）。
- **掩码形**：前 4 字节 + `***`；长度 ≤4 → 全掩 `***`；未配置 → `""`（不以 `***` 冒充已配置）。掩码形**不泄露长度**（同前缀不同长度 → 同掩码）。另给 `secrets.<key>.configured` 布尔。
- **写回保护**：`SetTextValue` 拒绝以 `***` 结尾的值（把 GET 读到的掩码存回去会毁掉真实 Key）；显式清除仍走空值路径（08 语义不变）。前端配套：输入框恒留空 = 不修改，独立「清除」按钮 + 二次确认。
- **半敏感 host 的口径**（票面要求落档）：`weather.api_host` **不掩码**，持证者原值可见。理由：官方文档明示"API Host 本身是身份认证的一部分"，但用户必须能核对/复制自己填的是哪个 Host（掩码会让配置页不可用）；风险由两道闸压住——写入白名单（下条）+ 读取需 token（本 ADR §1）。
- **日志脱敏**：服务开启日志只落裸地址；`/api/text` 写入不打值；串口 `weather key <值>` 属本地命令回显（与 `webcfg status` 同档，物理接口）。

### 4. S-06 → 和风 host 官方域白名单（**双闸**）

- **后缀集与来源**（2026-12-27 核实**当期**官方文档，中英双版一致；原文存档 `evidence/t60/round1/qw_api_host_{zh,en}.txt`，抓取路径 `https://dev.qweather.com/docs/configuration/api-host/`，socks5 代理）：
  - `qweatherapi.com`——专用 API Host，系统随机分配、帐号唯一（官方示例 `h2a9cf3mhs.xy.qweatherapi.com`；二级标签随机 → **按后缀放行**而非全名枚举）
  - `qweather.com`——传统公共地址 `api.qweather.com` / `devapi.qweather.com` / `geoapi.qweather.com`（官方明示 2026 起逐步停服，仍属官方域，存量设备可用）
- **判据**：归一化（剥 scheme / 截断路径查询锚点 / ASCII 小写 / 去空白与尾点）→ 主机名结构校验（字符集 `[a-z0-9.-]`、标签 1..63、无空标签、标签首尾非 `-`、**拒端口与 userinfo**——不静默剥离，避免掩盖用户输错）→ 官方后缀**点边界**匹配（拒 `evilqweatherapi.com`、`qweatherapi.com.evil.net`、裸 IP、自签域、非 ASCII/IDN）。
- **双闸**（缺一不可）：
  1. **配置面写入闸** = `WebConfigModel::SetTextValue`（Web / 串口 `weather host` / MCP 三通道**同一函数** → 一处生效，拒绝态文案同源 `WeatherHostAllowedHint()`）；
  2. **客户端执行闸** = `QWeatherClient::LoadConfig`——NVS 里即使被旧固件/其它路径写进非官方域，也**绝不发出** `X-QW-Api-Key`，改判"未配置"（天气页走引导态，降级契约：不伪造数据）。出厂默认（`secret_config.h`）同样过白名单。
- **归一化落盘**：存纯净 host（`https://ABC.qweatherapi.com/x` → `abc.qweatherapi.com`），消费方零解析。

### 5. 票 32 selftest 契约适配 = **持 token，不开豁免通道**

票面给了两个选项（内部直调豁免 / 持 token）。选**持 token**：豁免通道 = 在生产代码里多一条"无 token 也放行"的分支，正是本次加固要消灭的东西；而 selftest 持 token 走的就是手机扫码的**同一条**真实路径，端到端价值更高。selftest 由 7 项扩到 **13 项**（新增：无 token 读=403 / 无 token 改=403 且状态零改动 / 错 token=403 / 静态页豁免=200 / Key 掩码原值零出现 / 非官方 host 拒写且 NVS 零改动 / 官方 host 归一化放行）。

### 6. QR 基线语义核定（23 号 `23_webcfg_qr.png`）

真机每次 Start 的 token 随机 → **真机 QR 字节不可复现**。核定结论：**23 号仍是字节基线**，"每次不同"这一维度改由**形态断言**覆盖，两者并存（不是替换）：

- 字节基线可复现的前提是模拟器 QR 内容确定 → `MockWebConfig` 用**确定性** token（`kMockToken = "0a1b2c3d4e5f"`），基线一次性重抓（v2/25 模块/5px → **v3/29 模块/4px**，静区 4 → **6 模块**，比原几何更宽裕）。计数仍 **32 张**（`docs/USER_MANUAL.md` / 板级 `README.md` / `sim/README.md` 的"32 张"口径不变，另加 23 号语义说明）。
- 形态断言三层：① 宿主 `WebConfigModel::QrGeometryFor`（镜像 lv_qrcode 的 `scale = 画布/模块数` 整数除法 + 居中余量）覆盖**整条长度包络**（任意合法 IPv4 × 12 hex → v≤3 / 模块 ≥4px / 静区 ≥4 模块 / URL ≤42B）；② sim §12.2b 换 token 重渲染 → 几何恒定 + 模块图案指纹改变 + 同 token 图案复现；③ `verify_qr.py` **版本无关化**（版本由内容长度推导，不再硬编码 v2）+ 新增形态下限断言（模块 ≥4px、版本 ≤3、静区模块数）+ QR 内容改读测试写出的 sidecar（消除"脚本默认 URL vs 测试注入 URL"漂移）+ 断言内容携带 `?t=<12 hex>`。
- 变更归因证据：23 号新旧比对，差异**仅限** QR 白底框区（8044 px，bbox = 画布区 x36..160 y72..196）+ 状态栏时钟行（78 px，漂移型）；**其余区域 0 像素**（`evidence/t60/round1/diff_23_regions.py`）。

## Consequences

- **UX**：手机必须**扫码**进入（手动输屏显裸地址只能打开静态页，读写全 403，页面顶部横幅说明原因）；旧书签/历史 URL 每窗口失效；服务窗口内页面正常刷新不受影响（token 在 URL 里，刷新保持）。
- **屏显不变**：URL 文本行仍是裸地址（不含 token）；QR 从 v2 变 v3 → 模块 5px→4px、静区 20px→24px（6 模块）。可扫性离线证明（python-qrcode 基准矩阵 + OpenCV 解码）已绿；**真机手机实扫**留 v1.4.2 候选烧录轮人工尾项（Phase S 不烧录）。
- **接口面**：`WebConfigControl` 新增 `GetScanUrl()`（默认实现 = `GetUrl()`，Mock/真机各自覆写）；`WebConfigServer` 新增 `GetScanUrl()/SessionToken()/AuthorizeToken()`；`WebConfigModel` 新增 `Open(now,token)/Authorize()/session_token()` + 掩码/几何/token 静态方法；`weather_model` 新增白名单三函数。全部宿主可测。
- **残留风险（接受）**：① token 是 bearer——能在 LAN 嗅探到扫码 HTTP 请求者即可持证（但嗅到请求的人本来就读到了同一串；LAN 配置面无 TLS 属 08 既有形态，本 ADR 不改变）；② `GET /` 无 token 可达 → 攻击者可保活空闲窗口（只影响"何时自动关"，不影响机密性/完整性；且持证请求才刷新计时，打 API 无效）；③ 白名单是"官方域"信任，若和风被控/域名易主则失效（与 ADR-0001 基线② 同档）。
- **维护**：新增 `/api/*` 端点必须过 `GateToken`（audit_contract.py D 段机械守门）；新增秘密项在 `kTextKeys` 表加 `secret=true`；和风若变更域名，改 `weather_model.h` 两个常量（附文档来源与核实日期）。

## 关联

ADR-0001（威胁基线，本 ADR 落地其第 5 条）/ 票 60（实现）/ 票 08（原"无鉴权"决策，被本 ADR 取代）/ 票 31（QR 几何与离线验证）/ 票 32（selftest 契约，本轮扩为 13 项）/ 票 58（和风 API v1 迁移）/ 审计报告 S-05、S-06、S-07 / `ui/README.md` §2.12（实现口径）
