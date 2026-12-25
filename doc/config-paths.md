# SmartDNS 配置路径解析说明

> English version: [config-paths_en.md](config-paths_en.md)

本文记录 SmartDNS 各配置项与命令行参数的路径解析基准和默认值。

> 结论先行：**路径基准并不统一**。命令行参数按启动时 cwd 解析，配置文件内大多数指令按主配置文件所在目录解析，另有一批指令（`CONF_STRING` 和部分插件/geosite 参数）原样保存、按运行期 cwd 解析，`plugin` 还会先搜索固定系统目录。部署时**建议统一写绝对路径**。

## 一、基准分类

| 基准 | 出现位置 | 实现 |
|---|---|---|
| 启动时 cwd（`getcwd()`） | 命令行 `-c`、`-p` | `full_path()`（`src/utils/misc.c`） |
| 主配置文件所在目录 | 大多数配置指令 | `conf_get_conf_fullpath()`（`src/lib/conf.c`） |
| 原样保存 / 运行期 cwd | `CONF_STRING` 项、插件参数、`geosite-updater -d` | 直接 `strncpy` / `safe_strncpy` |
| 默认 `{cwd}/data` | `geosite-updater` 未配置 data-dir 时 | `_config_geosite_dat()`（`src/dns_conf/geosite.c`） |
| 固定系统目录列表 → 主配置目录 | `plugin` 裸文件名 | `_config_plugin()`（`src/dns_conf/plugin.c`） |

## 二、配置项与路径基准

### 命令行参数

| 参数 | 值类型 | 相对路径基准 | 默认值 | 说明 |
|---|---|---|---|---|
| `-c` / `--conf` | 文件 | 启动 cwd | `/etc/smartdns/smartdns.conf` | 绝对路径原样；`SMARTDNS_WORKDIR` 会在参数解析前 `chdir` 改变基准 |
| `-p` / `--pid-file` | 文件 | 启动 cwd | `/run/smartdns.pid`（无 `/run` 目录时 `/var/run/smartdns.pid`） | 以 `-` 开头时原样保留 |

### 配置文件指令

| 指令 | 值类型 | 相对路径基准 | 默认值 | 备注 |
|---|---|---|---|---|
| `data-dir` | 目录 | 主配置目录 | `/var/lib/smartdns` | 插件数据库默认目录 |
| `cache-file` | 文件 | 主配置目录 | `/var/cache/smartdns/smartdns.cache` | 创建目录 chown 失败且未显式配置时回落 `/tmp/smartdns.cache` |
| `log-file` | 文件 | 主配置目录 | `/var/log/smartdns/smartdns.log` | 父目录自动创建 |
| `audit-file` | 文件 | 主配置目录 | `/var/log/smartdns/smartdns-audit.log` | 父目录自动创建 |
| `bind-cert-file` | 文件 | 主配置目录 | `<配置目录>/smartdns-cert.pem` | 未配置且需要证书时自动生成 |
| `bind-cert-key-file` | 文件 | 主配置目录 | `<配置目录>/smartdns-key.pem` | 同上 |
| `bind-cert-root-key-file` | 文件 | 主配置目录 | `<配置目录>/smartdns-root-key.pem` | 同上 |
| `ca-file` | 文件 | 原样（`CONF_STRING`） | 空 | 传给 OpenSSL `CAfile` |
| `ca-path` | 目录 | 原样（`CONF_STRING`） | 空 | 传给 OpenSSL `capath` |
| `resolv-file` | 文件 | 原样（`CONF_STRING`） | `/etc/resolv.conf` | |
| `debug-save-fail-packet-dir` | 目录 | 原样（`CONF_STRING`） | `/tmp/smartdns` | 保存失败包时按需 `mkdir` |
| `conf-file` | 文件 / glob | 主配置目录 | 无 | 支持通配符，只取普通文件，去重，可递归；支持 `-g/--group` |
| `hosts-file` | 文件 / glob | 主配置目录（非绝对时再回退 cwd） | 无 | |
| `ip-set ... -f` | 文件 | 主配置目录 | 无 | |
| `domain-set ... -f` | 文件 | 主配置目录 | 无 | |
| `dnsmasq-lease-file` | 文件 | 主配置目录 | 无 | |
| `odhcpd-lease-file` | 文件 | 主配置目录 | 无 | |
| `plugin` | 插件库文件 | 裸文件名：固定系统目录列表 → 主配置目录；含 `/`：主配置目录 | 无 | 见下方搜索顺序 |
| `smartdns-ui.www-root` | 目录 | 主配置目录 | `/usr/share/smartdns/wwwroot` | WebUI 静态文件根目录 |
| `geosite-updater -d/--data-dir` | 目录 | 原样（运行期 cwd） | `{cwd}/data`（`getcwd()` 失败时回退主 `data-dir`） | `geosite-dat` 缓存/相对路径与 `geosite-db` 的基准 |
| `geosite-db` | 文件 / URL | 相对路径以 `geosite-updater -data-dir` 为基准 | 无（仅允许声明一次） | URL 源固定缓存到 `<data-dir>/geosite-db.dat` |

### 插件命令行参数（`plugin smartdns_ui.so [args]`）

| 参数 | 值类型 | 相对路径基准 | 默认值 | 说明 |
|---|---|---|---|---|
| `-r` / `--www-root` | 目录 | 原样（运行期 cwd） | 覆盖 `smartdns-ui.www-root` / 内置默认 | 优先级高于配置文件 |
| `--data-dir` | 目录 | 原样（运行期 cwd） | 主配置 `data-dir`（`dns_conf_get_data_dir()`） | 设置/统计库 `<data_path>/smartdns.db` 与查询日志库 `<data_path>/smartdns-log.db` |

### `plugin` 裸文件名搜索顺序（64 位）

1. `/lib64/smartdns`、`/usr/lib64/smartdns`、`/usr/local/lib64/smartdns`
2. `/lib64`、`/usr/lib64`、`/usr/local/lib64`
3. `/lib/smartdns`、`/usr/lib/smartdns`、`/usr/local/lib/smartdns`
4. `/lib`、`/usr/lib`、`/usr/local/lib`
5. 以上都不存在时，回退到主配置目录 `<配置目录>/<文件名>`

32 位系统跳过前两组（`lib64`）。

### `geosite-dat` 文件路径

在 `geosite-updater` 的 data-dir（见上表）基础上解析：

- `/...` 绝对路径：原样；
- `./...`：`<data-dir>/...`；
- `../...`：`<data-dir>/../...`（直接拼接，不做规范化）；
- 裸文件名：`<data-dir>/<文件名>`；
- URL：缓存到 `<data-dir>/<domain>-<filename>` 或 `<data-dir>/geosite-<name>.list`，目录不存在时自动 `mkdir`。

### `geosite-db` 文件路径

同样以 `geosite-updater` 的 `data-dir` 为基准解析：

- `/...` 绝对路径：原样；
- `./...` / `../...` / 裸文件名：相对 `<data-dir>` 解析；
- URL：固定原子发布到 `<data-dir>/geosite-db.dat`（目录不存在时自动 `mkdir`）。

## 三、需要注意的隐藏行为

### daemon 模式会 `chdir("/")`

`src/utils/daemon.c` 在 daemonize 时执行 `chdir("/")`。时序上：

- 配置解析（`dns_server_load_conf()`）在 daemonize **之前**，所以 fullpath 解析、`geosite-dat` 的 `{cwd}/data` 都按启动时 cwd 固化；
- 插件加载（`_smartdns_plugin_init()`）在 `_smartdns_init()` 中，位于 daemonize **之后**，此时 cwd 已变为 `/`。

因此插件运行期若使用相对路径或 `current_dir()`，基准会变成 `/`。典型例子是插件的 `geosite_cache_path()`：当 `geosite-updater` 未配置 data-dir 时使用 `current_dir()/data`，daemon 模式下得到 `/data`，与 C 侧配置期算出的 `<启动cwd>/data/...` 不一致。用 `-f`（前台模式）可避免。

### `cache-file` 的权限回落

- `_smartdns_create_cache_dir()`：创建缓存目录时若 chown 失败（通常是非 root）且**未显式配置** `cache-file`，会回落 `/tmp/smartdns.cache`；显式配置了则直接失败。
- `_smartdns_create_datadir()` 里另有一个分支：data 目录 chown 失败且 `cache-file` 为空时，会把 `cache-file` 设为 `/var/lib/smartdns`（数据目录）。

## 四、建议

- 部署配置中所有路径项**一律写绝对路径**，避免依赖 cwd 或配置目录；
- 常规配置文件内指令尽量依赖主配置目录基准；
- 给 `geosite-updater` 显式配置 `-data-dir`，避免默认 `{cwd}/data` 受启动方式和 daemon `chdir("/")` 影响。
