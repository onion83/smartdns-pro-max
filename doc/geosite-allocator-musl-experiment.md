# musl Geosite 分配器实验

Alpine 3.24.1 / musl 1.2.6 / GCC 15.2.0 / Rust 1.100.1，amd64。C -O2，Rust release。
构建镜像 ghcr.io/onion83/smartdns-pro-max-builder-base:amd64，digest sha256:77b79a123fb1f15fe361caaf3d1b8b19859877fc1ded79f7fdecc0784225311e。
主程序与插件动态依赖系统 musl；OpenSSL/curl 静态链接，已检查 DT_NEEDED 不包含 libssl/libcrypto/libcurl。
C jemalloc 静态库来自 tikv-jemalloc-sys 0.6.1+5.3.0-1-ge13ca993e8ccb9ba9847cc330696e02839f328f7 的源树，禁用 initial-exec TLS；Rust 使用 tikv-jemallocator 0.6.1 的前缀私有实例。
注意：手工 C 构建未注入 VERSION，mallctl 的版本字符串为 0.0.0-0-g000000missing_version_try_git_fetch_tags；这是版本元数据缺失，源树来源如上，不是官方发行包对照。正式集成应修正版本元数据并复验。
探针实际输出：

```
allocator=libc malloc_origin=/lib/ld-musl-x86_64.so.1 version=unavailable
allocator=jemalloc malloc_origin=/work/artifacts/jemalloc-c version=0.0.0-0-g000000missing_version_try_git_fetch_tags
```

## 方法

沿用 examples/benchmarks/allocator-geosite.conf.in，全部 11 份文件，与 glibc 实验相同输入及校验值（geosite-allocator-inputs.json）。每轮逐源校验并强制全部集合重放后才采样，未混入网络下载或编译负载。
首次 C -t 配置加载各 15 次；运行时四组合各 3 轮，每种变更 5 次。峰值 RSS 用独立 C 监测进程 wait4 采集。
构建时显式 --target 使 musl 主机 build-script 静态链接，无法 dlopen libclang；改为原生 musl cargo 构建，并用 RUSTFLAGS=-C target-feature=-crt-static，修正后成功。失败构建不参与结果。

## C 首次加载校验

| 分配器 | 中位数 ms | 峰值 RSS MiB |
|---|---:|---:|
| system | 87.39 | 12.18 |
| jemalloc | 84.05 | 13.23 |

## 完整加载与热更新

各指标为三轮指标的中位数。

| 组合 | 完整加载后 RSS MiB | 更新峰值 MiB | 替换一半 GFW ms |
|---|---:|---:|---:|
| musl 默认 | 20.19 | 22.94 | 63.82 |
| 进程 jemalloc | 25.51 | 30.04 | 64.39 |
| Rust 私有 jemalloc | 23.65 | 26.82 | 84.69 |
| 双份 jemalloc | 26.91 | 30.85 | 64.91 |

## 结论与边界

首次加载的 jemalloc 中位数仅小幅更低（约 3.8%），同时峰值内存更高；这个短期云端样本不能证明稳定提速。完整运行的三个 jemalloc 组合均占用更多内存，替换一半 GFW 场景没有改善。保留 musl 默认 mallocng。
双 jemalloc 的认证、配置、Geosite 下载与失败保留、真实 DNS、备份和自动更新集成测试通过；四组合基准均完成，DNS 探测无失败。
不能直接横向比较 glibc 的绝对耗时：两轮 GCC 版本及依赖链接方式不同。数据集约 173 KB，不代表百万域名或长期碎片压力。
本轮只增加实验报告与原始数据，不修改应用行为、不推送。完整构建脚本与日志位于 /workspace/cloud-maintenance/allocator-musl/，构建中间文件与主工作区隔离。
