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

## 附：主定时器与 geosite 的定时调度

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
