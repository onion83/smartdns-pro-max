# jemalloc 本地实验（2026-12-22）

分支：fix/audit-20261222；基线：4da709a。默认配置不启用替代分配器。未修改业务缓存算法或 GitHub Actions。

## 构建与边界

Debian 13 / glibc，Linux x86_64，GCC 14.2.0（C -O2），Rust 1.100.1（release）。
C 使用系统 libjemalloc.so.2，版本 5.3.0-3；Rust 使用 tikv-jemallocator 0.6.1 / tikv-jemalloc-sys 0.6.1+5.3.0-1-ge13ca993e8ccb9ba9847cc330696e02839f328f7，禁用 initial-exec TLS 以支持动态插件。
已用 LD_DEBUG 验证主程序 malloc/calloc/realloc/free 绑定 jemalloc；Rust 库包含私有 _rjem_ 符号、不导出同名 malloc/free。
进程级 jemalloc 同时可能接管 Rust System、SQLite 和其他 C 依赖的 libc 分配；不能称为只替换了 C 业务对象。Rust 私有分配器不接管所有 SQLite/C 分配。
本实验未构建 musl 包，没有证明生产 mallocng 与 jemalloc 的收益关系；C jemalloc 为动态链接，并非已完成静态发布集成。

## 可选构建

```sh
source /workspace/cloud-maintenance/env.sh
export BINDGEN_EXTRA_CLANG_ARGS="-isystem $(cc -print-file-name=include)"
# 默认
make WITH_UI=1 ALLOCATOR=system RUST_ALLOCATOR=system
# 此 Debian 实验环境使用已安装的运行库；有开发包时可省略 JEMALLOC_LIBS
make WITH_UI=1 ALLOCATOR=jemalloc RUST_ALLOCATOR=jemalloc JEMALLOC_LIBS=/usr/lib/x86_64-linux-gnu/libjemalloc.so.2
```

C allocator 切换有链接选择标记，会重新链接；更换同一选择下的库路径/链接参数时应清理或强制重建。Rust 也可用 cargo build --release --features build-release,jemalloc。
STATIC_DEPS 现有 OpenSSL/curl 逻辑未改；它不会自动把可选 jemalloc 变为静态库。

## 方法

从 examples/conf/smartdns.conf 派生配置，保留 cache-size 512、prefetch 与双栈选项；仅替换端口、插件和数据路径，删除公网 include，改用本地可控 UDP 上游，关闭持久化。每轮启动新进程、独立目录，结束后停止。
4 种组合各 3 轮，固定随机种子改变顺序；每轮 6,000 个不同域名查询促使淘汰，再对 100 个热点域名发起 6,000 次查询，最后 100 次缓存列表 API 序列化。
每轮缓存条目均为 512，热点阶段上游请求均为 100，确认 5,900 次缓存命中。随后主动清空，确认缓存列表为空，等待 12 秒观察 RSS。共 144,000 次有效 DNS 查询，1,200 次列表 API；失败断言会中止实验。
统计为各轮指标的中位数，不是将三轮样本混合后的 p95；延迟包含 Python 客户端、本机网络和服务端。CPU 未绑核，云主机调度存在噪声。

| 组合 | 峰值 RSS MiB | 清空后 12 秒 RSS MiB | 热点 DNS p95 ms | 列表 API p95 ms |
|---|---:|---:|---:|---:|
| 默认 libc / Rust System | 32.93 | 32.93 | 0.626 | 3.007 |
| 进程 jemalloc / Rust System | 36.26 | 34.16 | 1.159 | 3.931 |
| libc / Rust 私有 jemalloc | 33.20 | 21.84 | 0.574 | 3.003 |
| 进程 jemalloc / Rust 私有 jemalloc | 42.87 | 42.25 | 0.687 | 3.313 |

## 结论

- 本次没有证据支持默认启用进程级或双份 jemalloc：进程级组合的 DNS 尾延迟更差，双份组合峰值和空闲 RSS 均明显更高。
- Rust 私有 jemalloc 在本实验的清空后 RSS 较低；延迟差异区间重叠，不能据此宣称稳定性能提升。可以保留为可选方案，后续做更大缓存、并发和长时间运行验证。
- 这里 RSS 属于整个进程，包含 Rust、SQLite、日志队列和分配器；不能把全部差异归因于 DNS cache。cache-size 512 的短期实验不足以评估长期碎片。
- 默认保留 system。下一步更有价值的是 musl 实测、大缓存与长时间分配/淘汰，并单独隔离查询日志对内存的影响。

## 功能验证

双 jemalloc 组合通过现有 config_api.py：认证、配置校验和原子保存、Geosite 保存与下载、失败保留、符号链接、陈旧下载防覆盖、真实 DNS、并发 SQLite 备份和自动本地更新均通过。
基准本身对四种组合验证动态加载、响应内容、缓存命中、淘汰、列表读取和清空。
Makefile 的 jemalloc / system 插件入口均实际构建通过；C 端切换后也核对了 ELF 依赖。验证结束已恢复工作目录默认 C 和 Rust 构建，实验制品单独保留。
原始结果：allocator-experiment-results.json；可复现脚本：../test/benchmark-allocators.py。本地完整构建制品与日志位于 /workspace/cloud-maintenance/allocator-experiment 和 logs。

## 未 strip 的构建产物大小

| 文件 | 字节 |
|---|---:|
| system-c | 837696 |
| jemalloc-c | 837656 |
| system-rust.so | 9390112 |
| jemalloc-rust.so | 9855128 |

C jemalloc 还依赖系统共享库，上表不包含其安装体积；不能用主程序体积不变推断零成本。
