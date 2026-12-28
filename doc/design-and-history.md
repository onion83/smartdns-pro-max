# SmartDNS Pro Max — 设计意图与开发历史

> 本文档记录 `main` 分支（原 `feature/geosite`，SmartDNS Pro Max）的设计意图、主要历史修改，
> 以及开发过程中的关键架构决策与问题解决方案。功能层面的使用说明见
> [geosite-config.md](geosite-config.md)、[geosite-db.md](geosite-db.md)、
> [safe-config-updates.md](safe-config-updates.md) 与根目录 [ReadMe.md](../ReadMe.md)。
> English version: [design-and-history_en.md](design-and-history_en.md)。

---

## 1. 设计意图

### 1.1 背景

上游 [smartdns/smartdns](https://github.com/smartdns/smartdns)（原 pymumu/smartdns）是一个高速本地 DNS 服务器，
核心优势在于多上游并发解析与 IP 测速。但在「域名分流」这一真实使用场景中存在明显缺口：

- 缺少基于 **geosite 域名列表** 的分组分流机制（类似 v2ray/clash 生态的 geosite.dat 能力）；
- 没有远程列表的 **自动下载、变更检测与热重载**；
- 没有可视化手段管理 geosite 数据源，排障时也无法回答
  「这个域名为什么命中了这条规则、走了哪台上游」这类最常见的问题。

### 1.2 设计目标

随着 SmartDNS Pro Max 从单一功能分支演进为独立产品主线（`main`），设计目标已从最初的「geosite 域名分流闭环」扩展为六个核心支柱：

1. **Geosite 双引擎内核**：保留 `geosite-dat` / `geosite-set` 文本列表兼容性的同时，引入独立 [libgeosite](https://github.com/onion83/geosite-inspector)（`geosite-db`）支持二进制 `geosite.dat` 按需分类加载与 PCRE2 正则，辅以核心层 `/keyword:`、`/regexp:` 选择器与分层合并规则；
2. **统一真实查询诊断**：提供 `--check-domain-rule` CLI 与 WebUI 规则检查器，共用 `dns_server_trace_domain()` 真实查询管线输出完整 DAG（规则 ID、动作、cache 状态、服务器组、每台服务器的真实查询结果与动作链图 / DOT）；
3. **安全更新与原子发布**：配置文件与 Geosite 源统一采用「候选预校验 → 临时私有文件 → 原子替换」语义，避免半更新状态；热重载通过代际隔离保证缓存一致性；
4. **可观测性与双库维护**：将设置/统计库（`smartdns.db`）与查询日志库（`smartdns-log.db`）拆分以适配闪存/内存分层部署，提供在线备份、清理、完整性检查、VACUUM、统计重算及 Prometheus 指标接口；
5. **WebUI 管理与 API 边界**：复用 smartdns-ui Rust 插件，通过 FFI 暴露配置、Geosite 双引擎状态、缓存域名管理、规则检查、数据库维护与监控图表 API，统一登录校验与请求体大小限制；
6. **可复现构建与可控发布**：三份双架构 Dockerfile（amd64/arm64，`TARGETARCH`）覆盖 `builder-base` / `builder`（动态）/ `release`（全静态、内置 WebUI 与预置 `geosite-db.dat`）；GitHub Actions 与 Dependabot 收敛为按需手动触发。

### 1.3 架构分层

```
┌──────────────────────────────────┐
│  WebUI (Next.js 16, 静态导出)     │  可拖拽仪表盘 / 规则检查器 / Geosite / 数据库维护 / 配置编辑
├──────────────────────────────────┤
│  smartdns-ui 插件 (Rust cdylib)   │  Hyper HTTP API (6080) + Prometheus + WebSocket 终端
│   ├─ FFI 封装 (smartdns.rs)       │  JSON/状态导出、同步更新、配置校验、规则追踪
│   ├─ config_storage.rs           │  配置与候选文件原子保存
│   └─ db.rs                       │  双库管理：smartdns.db（设置/统计）+ smartdns-log.db（日志）
├──────────────────────────────────┤
│  C 核心 (src/)                    │
│   ├─ dns_conf/geosite.c          │  文本源管理、下载、diff、原子发布、热重载
│   ├─ dns_conf/domain_match.c     │  geosite-db (libgeosite) / keyword / regexp 与代际隔离
│   ├─ dns_conf/domain_rule.c      │  规则树、读写锁保护、重放与分组参数解析
│   ├─ dns_server/rule_trace.c     │  CLI 与 WebUI 共用的真实查询追踪管线
│   └─ smartdns.c                  │  CLI 入口 (--check-domain-rule) 与监控重启
└──────────────────────────────────┘
```

关键设计约束：

- **插件与主进程共享地址空间**（`dlopen` 加载），所有 Rust↔C 边界上由 C `malloc` 分配并返回的字符串，
  必须遵循「Rust 拷贝内容后调用 `libc::free()` 释放」的内存归属约定——**禁止**使用 `CString::from_raw()`
  接管，以免在启用 jemalloc 等异构分配器时引发跨分配器异常；Release 启用 `panic = "abort"`，
  回调与 FFI 边界禁止未受控 panic。
- **geosite 数据源与运行状态以 C 核心为唯一事实来源**。Rust 端不自行解析配置文件或二次推断规则状态，
  而是调用 C 侧导出的 JSON 接口，保证主配置与 `conf-file` 子配置天然一致。
- **CLI 与 WebUI 共享查询/校验逻辑**。规则检查共用 `dns_server_trace_domain()`，配置保存预校验复用
  当前二进制的 `-t --internal-check-config-file` 模式，避免“校验一套、运行一套”。

---

## 2. 历史修改记录

按时间线整理（完整提交历史见 git log，此处只列主要节点）。

### 2026-04 — geosite 内核与管理闭环成型

| 提交 | 内容 |
|------|------|
| `eec96d7` | 初始 geosite 域名列表支持：`geosite.c/h`（约 2400 行）、`domain_rule.c` 规则扩展、WebUI geosite 面板雏形 |
| `f6a7bd5` | 数据文件热重载支持；`a2ad637` 代码评审修复（哈希查找、reload 逻辑、日志清理）；`0b35f47` 修复 reload 崩溃 |
| `fd27448` → `50167f4` | `--check-domain-rule` CLI 多轮迭代：同步下载、代码去重、下载安全（临时目录 + 原子写入）、geosite 快速启动 |
| `6629d7f` / `ff0ee93` / `bb8288a` | Docker 构建管线重构、插件静态 release 支持、OpenSSL/libcurl 静态编译加固 |
| `3793493` / `c50ffaf` | geosite 文件元数据 API、单文件下载、reload 修复；**geosite 列表改由 C 哈希表经 FFI 导出**（解决 Rust 解析子配置失效问题） |
| `3c22682` | 子配置在线编辑 + 配置校验 API + 配置解析器修复 |

### 2026-05 — 规则链诊断增强与稳定性修复

| 提交 | 内容 |
|------|------|
| `cc84e3d` / `3fb2a10` / `ee2212e` | `--check-domain-rule` 与规则链 API：加入 `IpPingResult` 与 cache 字段、IPv6 服务器支持、按 `response_mode` 选择展示结果 |
| `f1b885f` / `873b456` | 下载内容无变化时正确重置 `last_update` 定时器（本地文件与 URL 两种路径） |
| `2201d89` / `2600079` | 激活 geosite 配置；修复 TCP ping use-after-free 崩溃（详见 §3.3） |
| `e2df55b` / `4541604` | 合并上游 fast_ping 竞态修复 |

### 2026-11 — 构建体系与文档完善

| 提交 | 内容 |
|------|------|
| `26adf04` | 构建支持 `LOCAL_DEPS_PREFIX`(/opt) 自定义依赖路径 |
| `55b289c` / `6c5338e` / `b62880e` | arm64 Dockerfile 重构、加 gdb/strace 调试工具、amd64 架构支持 |
| `824cfca` | musl 目标改用 bindgen-cli，修复 `http_server_stream` 编译错误 |
| `5c6a19b` / `bc5685e` | README 重写为 SmartDNS Pro Max fork 定位，跨仓库互链 |

改动规模（相对上游 `origin/master`，截至 2026-11）：

- C 核心：`src/` 23 个文件，约 **+4000 行**（geosite.c 单文件 ~2400 行）
- Rust 插件：`plugin/smartdns-ui/` 5 个文件，约 **+1500 行**（file_ops.rs ~675 行）
- 合计 32 个文件，**+5662 / -58**

### 2026-12 — 统一追踪管线、双引擎、安全加固与主线确立

| 主题 | 关键提交与摘要 |
|------|----------------|
| 规则追踪 DAG 与管线统一 | `f1ad32b` / `d979b41` / `c211434` / `9851705` (webui) — 核心直接输出 `role`/`parent`/`state` DAG；CLI 与 WebUI 共用 `dns_server_trace_domain()` 真实查询管线，支持非 IP rdata 与缓存控制 |
| 双数据库、仪表盘与 `soa-ttl` | `1b378115` / `683402f2` / `4ec1ef2` (webui) / `30bd8ce` (webui) — 拆分 `smartdns.db` 与 `smartdns-log.db` 并提供在线维护与分组备份 API；WebUI 新增可拖拽仪表盘图表；新增 `soa-ttl` 与批量删缓存 |
| 安全保存与 `geosite-db` 双引擎 | `81d58ffb` / `d25b2b59` / `8e72a49d` / `2862f3c1` / `c6a6913` / `17cb18f` (webui) — 配置保存全上下文预校验 + 原子替换；集成 [libgeosite](https://github.com/onion83/geosite-inspector) 实现按需分类加载、PCRE2 栈分配与规则分层 |
| Docker 与 WebUI 工具链 | `ef743493` / `71eea83e` / `1264178d` / `424ce48`–`47dbe9a` (webui) — 统一 `/smartdns` 布局、Alpine 3.25 与内嵌 WebUI；前端升级 Next.js 16 / React 19 / MUI 9 / ESLint 10 / `tsrs` 并补齐 iOS 15 兼容 |
| 上游合并、加固与 `main` 主线 | `f498542d` / `9b2f5e07` / `27f41e04` / `6fbf675b` / `4b0c5303` / `9fb8beb1` / `fd4766d` (webui) — 合入上游（含 Prometheus、DHCP 插件可选开关、多跳 CNAME 循环检测）；地址迁移至 `smartdns` 组织；加固连接与缓存代际隔离及 API 请求体上限；两仓切换默认分支为 `main`，CI/Dependabot 改为手动触发 |

改动规模（截至 2026-12-28，`HEAD` 相对官方上游，不含未提交文档/前端改动）：

- 主仓 `smartdns`（相对 `origin/master`，领先 **238** 个提交）：**155 个文件，+23,265 / -760**
  - C 核心 `src/`：61 个文件，**+9,767 / -366**
  - Rust 插件 `plugin/smartdns-ui/`：20 个文件，**+4,907 / -86**
  - 测试 `test/`：15 个文件，**+2,291 / -6**
  - 文档 `doc/`：33 个文件，**+4,263 / -0**
  - 其他（示例配置 / Docker / CI / `third_party` 等）：26 个文件，**+2,037 / -302**
- 前端 `smartdns-webui`（相对 `origin/main`，领先 **68** 个提交）：**89 个文件，+13,575 / -4,017**（不含 `package-lock.json` 为 88 个文件、**+9,234 / -708**；其中 `src/` 60 个文件、**+7,228 / -636**）

---

## 3. 关键问题与解决方案

开发过程中的关键实现与踩过的坑，按主题归类如下。

### 3.1 主定时器与 geosite 的定时调度

geosite 的 5 秒检查不使用缓存的时间轮，而是挂在查询主循环上；两者分工如下。

```
┌──────────────── 时间轮线程（1 秒一跳）────────────────┐
│ DNS 查询写入缓存 ──> tw_timer_list 挂表               │
│ 到期 ──> dns_cache_expired() ──> 删除 / 预取 / 重挂表 │
└───────────────────────────────────────────────────────┘
        （只服务 DNS 缓存，与 geosite 无交集）

epoll 主循环（100 ms 基础节拍）
├─ 每 10 拍：秒级维护（TCP 空闲、IPv6 就绪、缓存落盘、统计）
├─ sec % 5 == 0
│   ├─ hosts 更新
│   └─ geosite_check_and_download()
│       ├─ 按每个源的 interval 门控
│       ├─ 本地文件：stat/hash 检测 → 有变化 → 主线程立即 reload
│       └─ URL 源：pthread_create + detach 后台下载（阻塞 HTTP、ETag、重试）
│                        │
│                        └─ eventfd 唤醒主循环 → 主线程 reload
└─ 请求队列为空时，epoll_wait 睡到约 1 秒
```

**为什么 geosite 不共用缓存的时间轮**

- 缓存过期是"量大、回调极短、绝不阻塞"的定时，放独立线程最合适，1 秒分辨率也够用。
- geosite 的 5 秒检查是粗粒度任务，而且本地文件变化后的 reload 要改 ART 规则表、清 DNS 缓存，
  必须和查询处理在同一线程，所以它挂在主循环上，只做 stat/hash 这类轻量判断。
- URL 下载是阻塞 I/O（curl 超时可达数百秒，还带重试），放主循环会卡住所有 DNS 查询，
  因此每个源单独开一个 detached 线程；线程只负责下载，完成后用 eventfd 把"可以 reload 了"
  交回主线程。定时仍归主循环，下载线程不承担定时职责。

一句话：时间轮管缓存到期，主循环管周期性检查，geosite 的独立线程只用于避免阻塞下载。

### 3.2 geosite 子系统

**Rust 端无法感知 `conf-file` 子配置中的 geosite 指令**（`c50ffaf`）

- 问题：最初 `file_ops::get_geosite_list()` 在 Rust 端直接解析主配置文件文本，
  无法处理 `conf-file` 引入的子配置中的 `geosite-dat`，导致 WebUI 列表与实际生效规则不一致。
- 方案：C 端 `geosite.c` 新增 `geosite_dat_list_to_json()`，遍历已解析的
  `geosite_dat_table` 哈希表（`hash_for_each`），构建 `[{name, path, url, is_url}]` JSON 数组；
  Rust 端经 FFI 取回并释放 C 内存；前端按字母序展示，保存后主动失效缓存重新拉取。

**reload 时 argv 被破坏导致误解析 `-n`**

- 问题：`_config_domain_rules()` 内部调用 `getopt_long_only()` 会**重排 argv 数组**。
  热重载时若直接 replay 原始 argv，后续项会变成 `-n`，造成解析错乱。
- 方案：用 `calloc + memcpy` 构造 argv 浅拷贝传给解析函数，保护原始 replay argv。
  配套集成测试 `integration-test-geosite-reload.sh` 三步验证。

**下载无变化时 `last_update` 不重置**（`f1b885f` / `873b456`）

- 问题：远程 URL 返回 304 / 本地文件 mtime 未变时，更新定时器未重置，
  导致下一次周期到达后立即重复触发下载检测。
- 方案：分别在 URL 下载与本地文件两条检测路径上，于「无变更」分支中重置
  `last_update` 计时。
- **后续演进说明**：为避免覆盖文件变更检测基准，后续重构将两个时间戳彻底拆分——`last_check`
  仅作 `interval` 周期门控，`last_update` 保持为文件 mtime/hash 基准（或 URL 上次下载时间），
  不再用当前墙钟时间覆盖 `last_update`。现行语义以 [geosite-config.md](geosite-config.md) 为准。

### 3.3 稳定性（崩溃类）

**TCP ping use-after-free**

- 问题：`speed-check-mode tcp:443` 触发 TCP ping 时存在 use-after-free，
  实测导致进程崩溃。
- 方案：短期以 `speed-check-mode ping`（ICMP）规避（`2600079`），随后合并
  上游 fast_ping 竞态修复（`e2df55b`），并在 `2201d89` 中恢复 TCP ping 能力。

**fast_ping 竞态**

- 问题：上游 fast_ping 存在竞态条件，高并发探测时偶发崩溃。
- 方案：跟踪并合并上游修复，保持分支与 `origin/master` 定期同步（多次 merge）。

**geosite 热重载崩溃**（`0b35f47` / `f6a7bd5` 系列修复）

- 问题：reload 过程中规则表与缓存的一致性未保证，触发崩溃。
- 方案：重构 reload 逻辑（hash 查找替代线性扫描、分阶段替换规则表、
  清除受影响域名缓存），并做代码评审修复（`a2ad637`）。

### 3.4 规则链诊断（check-domain-rule）

**IPv6 服务器不支持**

- 问题：`_parse_server_addr()` 与 `_resolve_udp_query()` 只支持 IPv4。
- 方案：解析层支持 `[::1]:53` 格式；查询层改用 `sockaddr_storage` 与 `AF_INET6`。
  （该探测实现现已删除，见下条。）

**response_mode 展示不一致**（`3fb2a10` / `ee2212e`）

- 问题：规则链结果未反映实际生效的 `response-mode`；Rust 端把枚举值
  以数字直出，前端映射错乱。
- 方案：`domain_rule_check_result` 与 `domain_rule_resolve_chain` 增加
  `response_mode` 字段（默认取全局配置，规则级覆盖）；`FIRST_PING_IP` 取首个
  有 IP 的服务器，`FASTEST_RESPONSE` / `FASTEST_IP` 取 ping_ms 最小者；
  Rust→前端统一转换为字符串。（这套手写选择逻辑随后随探测路径一并删除，见下条。）

**curl 下载暂存文件安全**

- 方案：暂存文件移至系统临时目录（`$TMPDIR` → `P_tmpdir` → `/tmp`）；
  提取 `_geosite_download_one_url()` 公共核心函数供 async/sync 两路复用；
  `geosite_download_url_files_sync()` 覆盖 URL 下载（ETag/重试）与本地文件
  变更检测（mtime/crc32/md5）。

**CLI 与 WebUI 统一走 trace 查询管线**（`c211434`）

- 问题：CLI 的逐服务器结果由 `domain_rule.c` 自己实现同步探测（`_parse_server_addr`、
  `_resolve_udp_query`、并行 job、`_resolve_query_servers`），只覆盖部分协议，与运行时 /
  WebUI 的查询路径是两套代码；`response-mode`、超时等行为只能另行模拟，容易与实际运行结果分叉。
- 方案：删除整条手写探测路径（净删 645 行），CLI 改为和 WebUI 一样调用
  `dns_server_trace_domain()`，在同一个真实请求上同时产出 `RESULT:` 与 `TRACE:` 段，
  覆盖运行时支持的全部上游类型（UDP / TCP / TLS / HTTPS / QUIC / HTTP3）。异步管线不回报
  逐台上游的往返时间，因此逐服务器结果只给状态码 / CNAME / IP / TTL，不带 ms；无上游应答时
  显示 `[无上游应答]`。CLI 的最终呈现是文本结果 + 动作链终端图 + DOT，不提供 JSON 输出
  （需要结构化数据时走 WebUI 的 API）。
- 验证：UDP / TCP / TLS / HTTPS / QUIC / HTTP3 各配一个上游逐一实测，均返回逐服务器结果；
  QUIC 与 HTTP3 需要构建时 OpenSSL 提供 QUIC API（`--is-quic-supported` 为 0 时该配置会被
  直接拒绝）。测试容器内 `dns.adguard-dns.com` 只解析出 AAAA，故 QUIC 改用
  `quic://94.140.14.14 -host-name dns.adguard-dns.com`、H3 用
  `server-h3 https://223.5.5.5/dns-query -host-name dns.alidns.com` 验证。

### 3.5 构建与工具链

**Makefile 语法错误**（`c6517eb`）

- 主 Makefile：`export CFLAGS="$(pkg-config ...)"` 语法非法，
  改为 `export CFLAGS := $(shell pkg-config --cflags openssl)`；
- `src/Makefile`：`BASE_FILE_NAME` 引号定义错误，改为
  `-DBASE_FILE_NAME=\"$(notdir $<)\"`；非静态构建缺 `-lz` 导致 zlib 链接失败。

**musl 目标 bindgen**

- 问题：musl 静态编译时默认 bindgen 无法工作，且 `http_server_stream` 报编译错误。
- 方案：musl 目标改用 bindgen-cli（`824cfca`），并修复对应的流处理代码。

**动态镜像缺 libgcc**（`ef17b73`）

- 问题：runtime 镜像运行 cdylib 插件时因缺 `libgcc_s` 加载失败。
- 方案：runtime 镜像补装 libgcc。

**Rust 增量编译缓存导致旧产物被复用**

- 问题：C 头文件变更后，bindgen 生成的 bindings 可能来自缓存，行为不一致。
- 方案：约定每次 Docker 构建前 `rm -rf plugin/smartdns-ui/target`（已纳入项目构建约定）。

**macOS 本地编译不可行**

- 结论：FFI 与链接依赖 Linux 工具链，统一走 Docker（builder-base → builder/release 二阶段），
  本地 macOS 仅用于前端开发。

### 3.6 Geosite 双引擎与规则分层

**为什么要并存 `geosite-dat`（文本）与 `geosite-db`（二进制）**

- 文本列表便于手动增删和在线编辑，适合小型自定义名单；社区维护的大型 `geosite.dat` 动辄数十万条规则，
  若继续展开为原生 ART 节点会消耗大量内存且重载缓慢。
- `geosite-db` 通过 [libgeosite](https://github.com/onion83/geosite-inspector) 调用 `gs_open_selected()` **只解码活跃 `domain-rules` 引用的分类**，
  热更新时采用「私有候选文件 → 校验 → 原子替换 → 短锁切换」流程，失败保留上一代运行时，
  同时通过最大 4 代并发运行时上限防止高频重载造成内存膨胀。
- 正则引擎明确分工：手工 `/regexp:/` 沿用 libc POSIX ERE（零外部依赖），`geosite.dat` 内置正则使用
  PCRE2（由 `libgeosite` 的栈竞技场分配加速并限制匹配深度/堆）。
- 规则优先级固定为 `geosite-db` < `keyword` < `regexp` < 原生域名规则（同层按声明顺序首条命中、跨层按动作合并），
  详见 [geosite-db.md](geosite-db.md)。

### 3.7 安全配置保存与双数据库拆分

**为什么配置保存必须复用真实二进制做预校验**

- 配置错误直接落盘会导致下次重启失败。因此 `PUT /api/config/file` 先用当前运行的 `smartdns` 二进制执行
  隐藏校验模式（`-t --internal-check-config-file` + 候选内容 overlay），在完整主配置上下文中通过后，
  再通过同目录临时文件 + 原子 `rename` 提交；对单文件 bind mount 直接拒绝覆盖，避免截断破坏宿主挂载。
  详见 [safe-config-updates.md](safe-config-updates.md)。

**为什么要拆分 `smartdns.db` 与 `smartdns-log.db`**

- 设置与聚合统计属于低频写入、需持久化保存的数据（例如 OpenWrt 放 flash），而查询日志高频写入、体量大
  （常放 RAM 或独立磁盘）。拆分为两个 SQLite 库并保留旧单库自动迁移后，备份、清理、VACUUM 与损坏恢复
  均可按库独立控制。
- WebUI 备份管理按「备份类型 + 时间戳 + 批次后缀」严格分组，避免旧版单文件与新版双文件备份混组；
  恢复命令通过 `&&` 串联，只清理实际恢复数据库的 WAL / SHM 文件。

### 3.8 并发连接生命周期与代际隔离

**连接代际守卫（`conn_gen`）**

- 上游连接（TLS / HTTP/2 / QUIC / TCP）在异步事件线程与工作线程间存在重连竞态：旧事件若在重连后继续操作
  连接对象，可能误关或污染新连接。12 月底的加固为连接引入单调递增的 `conn_gen`，配合持锁 I/O、条件关闭接口
  与新连接建立时重置接收缓冲区，确保过期回调与过期握手结果自动失效。

**规则与缓存代际隔离（`policy_gen`）**

- 此前缓存代际守卫仅覆盖二进制 `geosite-db` 运行时，文本 Geosite 重载后，在途旧请求仍可能把失效答案回填进
  已清空的缓存。通过引入统一的 `policy_gen` 并在请求创建与 pending 合并阶段携带代际，热重载后两类引擎的
  在途请求均不会回写过期缓存。

**两遍式参数解析与 API 边界**

- 针对 `domain-rules` / `group-match` 支持附着式 `-gchild` / `--group=child` 写法，统一采用副本上的
  两遍 `getopt_long_only()` 预扫描，同时保留原始 replay `argv` 不被污染；配置分词器亦修正了空引号参数边界。
- HTTP API（包括登录等入口）统一通过 `collect_body_limited()` 按接口类别限制请求体上限，区分 `413`（超限）
  与 `400`（读取异常），防止异常请求无界占用内存。

### 3.9 主分支确立与 CI / 镜像治理

- **产品主线确立为 `main`**：在累计独立演进超过 200 个提交（含双引擎、规则追踪 DAG、双库管理与独立 WebUI）后，
  两仓默认分支从 `feature/geosite` 正式切换为 `main`，旧 `feature/geosite` 与历史 `master` 仅作归档快照；
  `origin` 始终指向官方上游（`smartdns/smartdns`、`smartdns/smartdns-webui`），保持定期合并能力。
- **CI 成本与可控性收敛**：日常构建与验证转向本地 Docker 统一执行，两仓 GitHub Actions（含发布打包）统一收敛为
  `workflow_dispatch` 手动触发，Dependabot 暂停自动 PR，避免无关提交与依赖噪音频繁触发云端构建。
- **发布镜像语义统一**：`Dockerfile.release` 固定将 `/smartdns/www` 内嵌于镜像而不声明为 volume，避免升级镜像后
  WebUI 被旧卷冻结；动态调试镜像（`Dockerfile.builder`）与发布镜像职责分离。
