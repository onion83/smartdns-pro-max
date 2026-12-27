# SmartDNS Pro Max — 设计意图与开发历史

> 本文档记录 `feature/geosite` 分支（SmartDNS Pro Max）的设计意图、主要历史修改，
> 以及开发过程中遇到的关键问题与解决方案。功能层面的使用说明见
> [geosite-config.md](geosite-config.md) 与根目录 [ReadMe.md](../ReadMe.md)。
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

本分支围绕「geosite 域名分流的完整管理闭环」展开，设定了四个目标：

1. **内核能力**：在 C 核心中实现 `geosite-dat` / `geosite-set` / `domain-rules` 规则体系，
   支持本地 list 文件与远程 URL 两种数据源，热重载规则时同步清除受影响的 DNS 缓存；
2. **诊断工具**：提供 `--check-domain-rule` CLI 与 WebUI 规则检查器，输出完整规则匹配链
   （规则 ID、动作、cache 状态、服务器组、每台服务器的真实查询结果、动作链终端图 / DOT）。
   CLI 与 WebUI 共用同一条真实查询管线，输出随配置与检查参数变化，不再各自实现一套查询；
3. **WebUI 管理**：复用 smartdns-ui Rust 插件，通过 FFI 暴露 geosite 数据源列表、文件元数据、
   单文件下载、强制下载、子配置编辑等 API，前端可视化编辑；
4. **可复现构建**：重构 Docker 构建管线（amd64/arm64，`TARGETARCH` 双架构合一），
   提供 builder-base（编译环境）/ builder（动态运行）/ release（静态发布，内嵌示例配置
   与 WebUI）三类镜像，并解决 Rust 插件静态编译（musl + OpenSSL/libcurl）问题。

### 1.3 架构分层

```
┌─────────────────────────────┐
│  WebUI (Next.js, 静态导出)   │  geosite 面板 / 规则检查器 / 配置编辑器
├─────────────────────────────┤
│  smartdns-ui 插件 (Rust cdylib) │  HTTP API (端口 6080) + SQLite
│   └─ FFI 封装 (smartdns.rs)  │
├─────────────────────────────┤
│  C 核心 (src/)               │
│   ├─ dns_conf/geosite.c      │  数据源管理、下载、diff、热重载
│   ├─ dns_conf/domain_rule.c  │  规则匹配、规则链导出 (check-domain-rule)
│   └─ smartdns.c              │  CLI 入口 (--check-domain-rule)
└─────────────────────────────┘
```

关键设计约束：

- **插件与主进程共享地址空间**（dlopen 加载），因此所有 Rust↔C 边界上的字符串
  都遵循「C malloc 分配 → Rust `CString::from_raw` 接管并释放」的内存归属约定，
  并避免 panic 跨越 FFI 边界。
- **geosite 列表以 C 哈希表 `geosite_dat_table` 为唯一事实来源**。Rust 端不自行解析
  配置文件，而是调用 C 侧导出的 JSON 接口，保证主配置 / `conf-file` 子配置中的
  geosite 指令天然统一生效。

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

### 2026-12 — 规则检查 DAG 与查询管线统一

| 提交 | 内容 |
|------|------|
| `f1ad32b` / `d979b41` | trace 事件增加 `role` / `parent` / `state`，核心直接给出 DAG；渲染层不再从线性顺序推断 |
| `878c487` / `9c52a83` / `70beaad` / `3f39740` | DAG 呈现修正：ipset/nftset 按集合合并、match 摘要去重、SOA 节点按配置指令命名、补上 speed-check 与 response-mode 的取值 |
| `29cd02b` / `d096149` | 并发上游晚到的应答保留在 fan-out 中；DOT 输出保留完整节点标签 |
| `5f73308` / `e71b04f` / `c85585c` | `--trace-domain-rule` 并入 `--check-domain-rule`；检查不再绑定监听端口；退出前完整 teardown，消除退出时的 SIGSEGV |
| `4c90601` / `76d995d` / `f4d6483` / `46c9178` / `2f5f54a` | 追踪查询恢复逐服务器结果、非 IP 记录 rdata、`clear_cache` / `query_all_servers` 与缓存命中状态；追踪请求禁用 dualstack 优选 |
| `a589f73` / `c211434` | 删除 WebUI API 的静态解析路径；CLI 统一走 `dns_server_trace_domain()`，移除 645 行手写探测，逐服务器结果不带 ms |
| `2a5e547` | `--check-domain-rule` 直接使用已缓存的 geosite 源，不再发起网络请求 |
| `bd6f3d4` | 合并上游 `origin/master` |
| `9851705` / `7a4aeb1` (webui) | 规则检查器按 `role` / `parent` 绘制 DAG；修正并列 join 的走线 |
| `d87c38d` / `f7dd051` / `cdfeb6b` / `342100e` | 文档同步：共用查询管线、QUIC / H3 实测、主定时器分析 |

### 2026-12 下旬 — 数据库拆分、安全保存与 geosite-db 二进制引擎

| 提交 | 内容 |
|------|------|
| `1b378115` 等 | 设置/统计库（`smartdns.db`）与查询日志库（`smartdns-log.db`）拆分；新增 `/api/database/{info,backup,backups,cleanup,check,vacuum,recalculate}` 维护接口与 WebUI 可拖拽仪表盘图表 |
| `683402f2` | 新增全局/规则级 `soa-ttl` 配置（及 `minimum` 抬升）与 `DELETE /api/cache/domains` 单条/批量删除 |
| `81d58ffb` / `d25b2b59` | 配置保存改为完整主配置上下文预校验（`SMARTDNS_INTERNAL_CONFIG_CHECK=1`）+ 原子替换；Geosite 改用严格共享解析器与私有候选原子发布 |
| `8e72a49d` / `c2632d8e` | 引入独立 `libgeosite` 实现 `geosite-db` 按需分类加载与 `/keyword:`、`/regexp:` 核心选择器，WebUI 新增 `geosite.dat*` 维护与统计入口 |
| `ef743493` / `6dc4e6e7` / `9d9d8db3` | Docker 统一 `/smartdns` 布局、Alpine 3.25 运行时与预置 `geosite-db.dat`；修复 monitored restart 与多跳 CNAME loop 检测（返回 `SERVFAIL`） |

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
- 方案：约定每次 Docker 构建前 `rm -rf plugin/smartdns-ui/target`（已写入 CODEBUDDY.md）。

**macOS 本地编译不可行**

- 结论：FFI 与链接依赖 Linux 工具链，统一走 Docker（builder-base → builder/release 二阶段），
  本地 macOS 仅用于前端开发。
