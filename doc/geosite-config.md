# Geosite 配置说明

> English version: [geosite-config_en.md](geosite-config_en.md)

Geosite 模块提供基于域名列表的分组规则管理，支持本地文件和远程 URL 数据源，
以及运行时热更新（自动下载、diff 比较、增量删除/添加规则、清除对应 DNS 缓存）。

---

## 指令一览

| 指令 | 说明 |
|------|------|
| `geosite-updater` | 全局更新配置（间隔、算法、HTTP 参数等） |
| `geosite-dat` | 注册一个域名数据源（本地文件或远程 URL） |
| `geosite-set` | 将多个 geosite-dat 组合为一个集合 |
| `domain-rules` | 引用 geosite-set，对匹配域名应用 DNS 规则 |

---

## geosite-updater

全局更新参数，影响所有 geosite-dat 的下载和变更检测行为。

```
geosite-updater [interval] [options...]
```

### 位置参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `interval` | 所有 geosite-dat 的默认**后台检查间隔**（秒），覆盖单条 `geosite-dat` 未指定时的值 | `300`（5 分钟） |

### 选项

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `-data-dir DIR` | URL 数据源的本地缓存目录 | `{工作目录}/data` |
| `-diff-algo ALGO` | 文件变更检测算法：`mtime`、`crc32`、`md5` | `mtime` |
| `-http-use-etag yes/no` | 是否使用 HTTP ETag 条件请求（需编译启用 libcurl） | `no` |
| `-user-agent UA` | HTTP 下载的 User-Agent | `smartdns/{version}` |
| `-http-timeout SEC` | 单次 HTTP 下载超时（秒），范围 1-3600 | `300` |
| `-http-retry N` | 下载失败重试次数，范围 0-5 | `2` |
| `-http-retry-intval SEC` | 重试间隔（秒），范围 1-60 | `3` |

### 示例

```conf
geosite-updater 300 -data-dir /smartdns/data -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 \
                  -http-retry 3 -http-retry-intval 3
```

---

## geosite-dat

注册一个域名列表数据源。可以是本地文件路径或远程 URL。

```
geosite-dat <name> <file-or-url> [interval] [options...]
```

### 参数

| 参数 | 说明 |
|------|------|
| `name` | 数据源名称（唯一标识），如 `google`、`gfw` |
| `file-or-url` | 本地文件路径或 HTTP(S) URL |
| `interval` | 后台检查间隔（秒），覆盖全局默认值。`0` 表示关闭后台自动检查（**不影响** WebUI 保存触发的即时重载） |

### 选项

| 选项 | 说明 |
|------|------|
| `-name NAME` | 数据源名称（同位置参数） |
| `-file FILE` | 文件路径或 URL（同位置参数） |
| `-interval SEC` | 更新间隔（同位置参数） |

### 文件路径规则

| 路径格式 | 解析方式 | 示例 |
|----------|----------|------|
| 绝对路径 | 直接使用 | `/etc/smartdns/google.list` |
| `./xxx` 或 `../xxx` | 相对于 data-dir | `./google.list` → `{data-dir}/google.list` |
| 纯文件名 | data-dir + 文件名 | `google.list` → `{data-dir}/google.list` |
| `http://...` 或 `https://...` | 远程 URL，自动下载到 data-dir | `https://example.com/domains.list` |

### URL 缓存文件命名

URL 源的本地缓存文件自动存放在 data-dir 下，命名格式为 `{域名}-{文件名}`：
- `https://example.com/path/gfw.list` → `{data-dir}/example.com-gfw.list`
- `https://raw.githubusercontent.com/xxx/domains` → `{data-dir}/raw.githubusercontent.com-domains`

### 与 `--check-domain-rule` 的关系

`smartdns --check-domain-rule` 在匹配规则前会同步准备 URL 源，但只下载**本地还没有缓存文件**的源；
已有缓存的源直接使用，不再发起网络请求（避免每次检查都等一次 HTTP）。需要强制刷新时用 WebUI
的「下载」按钮，或调用内部的 `geosite_download_url_files_sync_force()`，它会忽略缓存重新下载。

缓存命中时检查命令打印：

```
  cn-services: cached, skip download (/var/lib/smartdns/example.com-cn.list)
```

真正发生下载时会逐源打印进度，避免长时间无输出被误认为卡死：

```
  cn-services: downloading https://example.com/cn.list ...
  cn-services: downloaded
```

### 域名列表格式

每行一个域名，支持以下格式：

```
# 注释行
*.google.com          # 通配符匹配
.example.com          # 后缀匹配（等价于 *.example.com + example.com）
+example.com          # 包含匹配（匹配自身及所有子域名）
google.com            # 精确匹配
xn--nxasmq6b.com      # Punycode 域名（自动从 UTF-8 转换）
```

### 示例

```conf
# 本地文件，30 秒检测一次变更
geosite-dat tencent /smartdns/data/tencent.list 30

# 纯文件名，自动在 data-dir 下查找
geosite-dat google google.list

# 远程 URL，使用全局默认间隔
geosite-dat gfw https://raw.githubusercontent.com/.../gfw.list

# 远程 URL，60 秒更新间隔
geosite-dat openai https://raw.githubusercontent.com/.../openai.list 60

# 禁用自动更新
geosite-dat custom /etc/smartdns/custom.list 0
```

---

## geosite-set

将多个 geosite-dat 组合为一个集合，便于在 `domain-rules` 中一次性引用。

```
geosite-set <set-name> <dat1> [dat2] [dat3] ...
```

### 参数

| 参数 | 说明 |
|------|------|
| `set-name` | 集合名称 |
| `dat1, dat2, ...` | 引用的 geosite-dat 名称（必须已注册） |

### 示例

```conf
# 定义数据源
geosite-dat tencent /smartdns/data/tencent.list
geosite-dat sina /smartdns/data/sina.list
geosite-dat google google.list

# 组合集合
geosite-set cn-services tencent sina
geosite-set search-services google
```

---

## domain-rules（引用 geosite-set）

使用 `/geosite-set:名称/` 语法在 `domain-rules` 中引用 geosite-set。

```
domain-rules /geosite-set:<set-name>/ [options...]
```

当 geosite-set 中的任何数据源发生变更时，对应的 domain-rules 会自动热更新：
- 删除已移除域名的规则和 DNS 缓存
- 新增域名自动添加规则

### 示例

```conf
# cn-services 集合中的域名使用国内 DNS 服务器
domain-rules /geosite-set:cn-services/ -n cn

# gfw 集合中的域名使用代理 DNS
domain-rules /geosite-set:gfw-services/ -n free

# 广告域名返回空地址
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1
```

---

## 完整配置示例

```conf
# 上游 DNS 服务器分组
server 223.5.5.5 -g cn -e
server 8.8.8.8   -g free -e
server 119.29.29.29 -g default

# 全局更新配置
geosite-updater 300 -data-dir /smartdns/data -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 -http-retry 3

# 数据源定义
geosite-dat tencent /smartdns/data/tencent.list 30
geosite-dat sina    ./sina.list 30
geosite-dat gfw     https://raw.githubusercontent.com/.../gfw.list 60
geosite-dat openai  https://raw.githubusercontent.com/.../openai.list
geosite-dat ad      https://raw.githubusercontent.com/.../category-ads-all.list

# 集合定义
geosite-set cn-services tencent sina
geosite-set ai-services openai
geosite-set gfw-services gfw
geosite-set ad-services ad

# 规则引用
domain-rules /geosite-set:cn-services/ -n cn
domain-rules /geosite-set:ai-services/ -n free -address #6
domain-rules /geosite-set:gfw-services/ -n free
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1
```

---

## 运行时行为说明

### 启动阶段

1. 解析 `geosite-updater` 全局配置
2. 解析 `geosite-dat`，注册数据源：
   - **本地文件**：验证存在，记录初始状态（mtime/crc32/md5），缓存域名列表
   - **远程 URL**：本地缓存存在时直接使用并快照域名列表（供 diff）；不存在时不阻塞启动，
     在首个周期检查（启动约 5 秒后）异步提交下载，失败会在下个周期自动重试（每 5 秒）直至成功
3. 解析 `geosite-set`，建立集合引用关系
4. 解析 `domain-rules`，将域名加载到 ART 树

### 运行时更新（Linux）

1. 主循环每 5 秒做一次周期检查；每个数据源按自身 `interval` 门控（门控时间戳与文件
   mtime/hash 检测基准相互独立）
2. **URL 数据源**：到期的源提交后台线程异步下载（不阻塞主循环）；下载完成后经 eventfd
   通知主线程执行 `geosite_reload_rules()`
3. **本地文件**：到期的源用 stat/hash 做廉价变更检测；检测到变化后在主循环内同步执行
   `geosite_reload_rules()`
4. `geosite_reload_rules()` 的行为：
   - 比较新旧域名列表（纯内存 diff），删除已移除域名的 ART 规则
   - 重放保存的规则 argv，按新文件内容重新展开全部域名规则
   - 内容真有增删时执行 `dns_cache_flush()` 清空 DNS 缓存（内容未变化的 reload 不清缓存）
5. 更新完成后交换域名缓存，等待下次变更检测

### 热重载范围与生效时效

> **重点：目前热重载仅覆盖 geosite 数据文件的内容（域名列表）。**
> 其他一切变更——包括 `geosite-dat` / `geosite-set` / `domain-rules` 定义行、server 配置、
> 全局参数等任何配置文件内容——都**不在热重载范围内，必须重启服务才能生效**。

```
                      geosite 数据文件内容变化
                                │
           ┌────────────────────┴────────────────────┐
           │                                          │
   WebUI 编辑保存（主动）                    外部修改 / URL 订阅（被动）
           │                                          │
  PUT /api/config/geosite/file             周期检查（每 5 秒 tick，
           │                                按 interval 门控）
  geosite_dat_mark_updated()                        │
           │                              变更检测（mtime / crc32 / md5）
           └────────────────────┬─────────────────────────┘
                                │
                   geosite_reload_rules()（同步执行）
                                │
        ┌───────────────────────┼────────────────────────┐
        │                       │                        │
  diff 新旧域名列表         重放保存的规则 argv      内容有增删？
  删除已移除域名的规则     按新文件内容重新展开            │
                                                是 → dns_cache_flush()
                                                否 → 跳过（不清缓存）
                                │
                  后续查询立即使用新规则，无需重启
```

| 变更 | 生效方式 |
|------|----------|
| WebUI 中编辑保存 geosite 文件 | **立即生效**：写盘后调用 `geosite_dat_mark_updated()` 同步 reload，不经过 interval 门控 |
| 外部修改本地文件（scp/vim 等） | 按 `interval` 周期检测后自动 reload（延迟 ≤ interval + 5 秒） |
| URL 订阅更新 | 下载完成即 reload；等待时间取决于订阅轮询间隔（`interval`） |
| 修改 smartdns.conf（`geosite-dat` / `geosite-set` / `domain-rules` / server 等定义） | **需重启服务**，不在热重载范围内 |

`interval` 只控制后台轮询频率（外部编辑检测、订阅更新检查）。希望外部修改更快生效时，
把对应 `geosite-dat` 的 `interval` 调小即可；`interval=0` 不影响 WebUI 保存的即时生效。

### 变更检测算法

| 算法 | 说明 | 适用场景 |
|------|------|----------|
| `mtime` | 比较文件修改时间（默认） | 本地文件，低开销 |
| `crc32` | 比较 CRC32 校验和 | URL 下载文件，需要准确检测内容变化 |
| `md5` | 比较 MD5 哈希 | 最高准确度，计算开销略大 |

`crc32` / `md5` 在文件 mtime 未变化时直接跳过哈希计算（mtime 快速路径），周期检查开销接近 `mtime` 算法。

### 启动日志

正常运行后，geosite 功能会输出 NOTICE 级别日志：
```
[2026-04-03 14:00:00,000][NOTICE] ... geosite feature geosite-mod-202604031400
[2026-04-03 14:00:00,000][NOTICE] ... geosite: 8 dat source(s) (3 local, 5 url), 5 set rule(s), interval=300, diff_algo=crc32
```

更新时会输出 INFO 级别日志：
```
[2026-04-03 14:05:00,000][ INFO] ... geosite: tencent changed (crc32), reloading domain rules
[2026-04-03 14:05:00,100][ INFO] ... geosite: reload complete, 15230 domains added, 12 rules removed
```

WebUI 保存 geosite 文件时立即触发 reload，输出：
```
[2026-04-03 14:05:00,000][ INFO] ... geosite-dat tencent: file updated, reloading domain rules
```

---

## 附：SmartDNS 主定时器实现分析

> 这一节看本分支运行时的两套时间机制：给缓存过期用的时间轮线程，以及查询服务主循环的节拍。
> geosite 的 5 秒检查属于后者，和 `dns_timer_*` 无关。

### 1. 两套时钟

| | 时间轮线程 | epoll 主循环 |
|---|---|---|
| 入口 | `dns_timer_init()` → `tw_init_timers()` | `dns_server_run()` |
| 节拍 | 固定 1 秒 | 基础 100 ms，空闲拉长到约 1 秒 |
| 线程 | 独立 pthread | 主线程 |
| 负责 | DNS 缓存项到期 | TCP 空闲回收、IPv6 就绪检测、hosts 更新、geosite 检查、统计、缓存落盘 |

把两者拆开是有意的：缓存过期数量大、单个回调极短，放在独立线程不会打扰查询事件循环；
geosite 热重载要改规则表、刷 DNS 缓存，必须与查询处理串行，所以只能留在主循环。

### 2. 五级时间轮

`struct tw_base` 是 Linux 内核风格的五级时间轮：

- `tv1`：1024 个槽（`TVR_BITS = 10`），每槽 1 秒，覆盖 1024 秒；
- `tv2`–`tv5`：各 64 个槽（`TVN_BITS = 6`），每级跨度放大 64 倍；
- 总跨度 `MAX_TVAL = 2^(10 + 4×6) - 1` 秒，约 2^34 秒（约 545 年），超出则夹到上限；
- 定时器是 `struct tw_timer_list`，内嵌 `list_head`，由使用者嵌入自己的对象（缓存项），入轮零分配。

调用方传的是**相对秒数**。`tw_add_timer()` 在自旋锁内换算成逻辑时刻：

```c
timer->expires += base->jiffies - 1;
```

随后按 `expires - jiffies` 选层：小于 1024 秒进 `tv1`，更大依次进 `tv2`…`tv5`；
已经过期的（差值为负）放进 `tv1` 当前槽，下一跳触发。

### 3. 运行线程

`timer_work()` 是常驻线程，循环三步：

1. `run_timers()` 处理当前这一跳；
2. 以启动时刻为基准，把下一次唤醒对齐到 1 秒边界（`expect_time = start_time + n × 1000`），
   避免回调耗时累积成漂移；
3. `pthread_cond_timedwait()` 睡到该时刻；同一个条件变量兼作退出信号，时钟用 `CLOCK_MONOTONIC`。

`run_timers()` 里：

- `jiffies` 低 10 位为 0（`tv1` 回绕）时级联 `tv2`；`_tw_cascade()` 返回的是桶索引，
  只有索引为 0（下一级回绕）才继续向下级联，`tv3` / `tv4` / `tv5` 依次如此；
- 整个 `tv1` 当前槽摘到临时链表，`jiffies++`，再逐个回调；
- **回调前释放自旋锁**，所以回调里可以安全地 `add` / `del` / `mod` 定时器——缓存过期
  回调正依赖这一点。

代价是回调在时间轮线程上串行：任何一个回调阻塞，都会推迟该线程上所有缓存项的过期，
逻辑时间也会落后墙钟。目前回调只做缓存操作和预取提交，不做网络等待，所以影响可控。

### 4. 逻辑时间：不追平，不补触发

`jiffies` 初始化自 `gettimeofday()` 的秒数，之后每跳加一。它不是墙钟，而是"时间轮走过的秒数"：

- NTP 前后调整墙钟，不会让定时器跳变或回退；
- 进程被暂停（SIGSTOP、容器冻结、宿主机休眠）后恢复，`jiffies` 不会追平墙钟，
  到期任务统一顺延，不会集中补触发；
- 回调变慢时 `jiffies` 也只按跳前进，过期时间整体变晚，但不会跳过某个槽。

对 DNS 缓存这是合适的取舍：晚一点删除过期项只是让缓存多留一会儿，而墙钟跳变导致大批
缓存同时失效才是更糟的行为。

### 5. 精度与边界

- 分辨率 1 秒，不支持亚秒定时；到期点记为"加入时 jiffies + timeout - 1"，实际触发误差
  在 1–2 跳内，通常略早。
- `tw_add_timer()` 不检查是否已在轮上；对已挂起的定时器必须用 `tw_mod_timer*()`。
  缓存的写法是"先 `dns_timer_mod()`，返回 0（原本未挂起）才 `dns_timer_add()`"。
- `tw_mod_timer_pending()` 只调整已挂起的定时器，未挂起时返回 0 且不入轮；
  `tw_mod_timer()` 无条件重新入轮。
- 停止时 `dns_timer_stop()` 只停线程并 join，`base` 仍可 `del`；等缓存析构完才
  `dns_timer_destroy()`。`_smartdns_exit()` 正是先停定时器，再退出客户端/服务器，
  避免回调访问正在销毁的对象。

### 6. 唯一使用者：DNS 缓存

本分支里时间轮只有 `src/dns_cache.c` 一个用户。缓存项插入时挂表；到期时
`dns_cache_expired()` 调用 `_dns_server_cache_expired()`，按返回值处理：

| 动作 | 行为 |
|---|---|
| `OK` | 释放一次引用；若启用了预取，条目留给预取响应更新 |
| `UPDATE` | 按 `info.timeout` 重新挂表（当前无调用者返回此值） |
| `DEL` | 删除缓存项（摘 hash、摘链、删定时器） |
| `RETRY` | 注释意图是 5 分钟后重试（`DNS_CACHE_FAIL_TIMEOUT`） |

挂表时间不是裸 TTL：`_dns_server_get_cache_timeout()` 会结合 `prefetch`、`serve-expired`、
EDNS0 DO 等配置计算；关闭预取时，非 NOERROR 结果到期即删。

值得注意的一处实现细节：回调执行时定时器已经从轮上摘下，而 `dns_timer_mod()` 现在只修改
已挂起的定时器（`tw_mod_timer_pending()`），所以回调里的 `UPDATE` / `RETRY` 分支不会真正
重新挂表，只会释放一次引用。预取成功时由预取响应里的 `dns_cache_update_timer()` 重新挂表，
正常路径不受影响；预取提交失败（`RETRY`）时条目会留在哈希中，直到被同名查询覆盖或容量
淘汰。它不会被当作有效缓存返回（查找后还有 TTL 判断），但与"5 分钟后重试"的注释不一致。

### 7. 主循环的 100 ms / 1 秒 / 5 秒

`dns_server_run()` 以 100 ms 为基础节拍：

- 每个节拍调用 `_dns_server_period_run(msec)`；`msec % 10 == 0` 时执行秒级维护
  （TCP 空闲检查、IPv6 就绪检测、缓存落盘、统计）；
- 秒计数器 `sec` 每执行一次秒级维护加一，`sec % 5 == 0` 时更新 hosts 文件并调用
  `geosite_check_and_download()`；
- 请求列表为空时，把 `msec` 向上取整到 10 的倍数，`epoll_wait` 最长睡约 1 秒，
  降低空闲 CPU，同时保证秒级任务不被跳过；
- 主循环停顿后恢复时，只按当前 `msec` 执行一次维护，错过的秒不会逐秒补跑；因此
  5 秒检查按"执行次数"计数，停顿后顺延，不补触发。

geosite 的 URL 下载不在主循环里做：到期的源提交给后台线程，下载完成写 eventfd 唤醒
主循环，再由主线程执行 `geosite_reload_rules()`。这也是时间轮不参与 geosite 的原因——
热重载需要主线程上下文，而不是一个"到点执行"的短回调。

### 8. 小结

- 缓存过期：独立时间轮线程、1 秒分辨率、逻辑时间、可重挂可删除、回调串行；
- 服务维护：查询主循环、100 ms 基础节拍、1 秒维护、5 秒 geosite/hosts、空闲降频；
- 两者都不依赖墙钟，暂停后顺延不补偿；
- 边界清晰：时间轮只处理"单对象、短回调、不阻塞"的定时；需要主线程上下文或可能阻塞
  的工作，交给主循环或后台线程 + eventfd。
