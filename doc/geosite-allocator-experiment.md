# 完整 Geosite 数据集的分配器实验

本地分支 fix/audit-20261222。沿用上一轮同一批 C -O2 / Rust release 制品，Debian/glibc x86_64；不是 musl 测试。

## 数据与加载屏障

本次使用 examples/conf/geosite.conf 中全部 11 个有效 geosite-dat，以及对应 geosite-set/domain-rules，不是只加载 GFW。
来源 MetaCubeX/meta-rules-dat，固定提交 35c897fd08a7e79cdc5b75a8a7a8057baa52284f；先下载为本地快照，网络耗时不参与分配器对比。
原始文本合计 10,076 行、173,144 字节；行数不是去重域名数。各文件 SHA256 见 geosite-allocator-inputs.json。

| tag | 原始行数 | 字节 |
|---|---:|---:|
| ad | 916 | 17671 |
| ai | 250 | 4843 |
| apple | 1675 | 34738 |
| crypto | 247 | 3853 |
| gfw | 4474 | 68893 |
| meta | 557 | 9960 |
| microsoft | 760 | 15856 |
| netfix | 24 | 454 |
| openai | 29 | 672 |
| tld-!cn | 817 | 6713 |
| win-spy | 327 | 9491 |

模板：../examples/benchmarks/allocator-geosite.conf.in。保持所有示例数据源、集合、分流规则；替换数据路径、端口和上游，并额外加入确定性测试地址。缓存关闭，以免 DNS cache 掩盖规则行为。
每个运行时样本启动独立进程：登录后校验 11 个 tag 精确齐全，逐源执行同内容保存，随后对 GFW 加一条域名再回退，强制所有集合完成候选解析和规则重放，返回成功后才采样。任何文件缺失或解析失败均使该轮失败。
四组合各 3 轮，变更场景每轮 5 次；检查真实 DNS 响应。首次监听就绪时间含 Rust 初始化和登录开销；完整就绪时间还含加载屏障，不能当作纯 C 解析耗时。

## 单独测 C 配置加载

额外运行 smartdns -t，完整配置加载校验，system 和 jemalloc 各 15 次、交错随机顺序。此路径不启动 Rust 插件。耗时包含进程/动态库启动，并非仅解析器内部耗时。
用小型 C 父进程 wait4 采集子进程最大 RSS，避免 Python 启动子进程时的内存高水位影响统计。

| C 分配器 | 加载校验中位数 ms | 最大 RSS 中位数 MiB |
|---|---:|---:|
| system | 72.20 | 10.81 |
| jemalloc | 84.48 | 12.54 |

## 全部加载后及热更新

以下各指标先在每轮计算，再取三轮中位数。完整加载后 RSS 是验证屏障完成、查询和无变化预热后的进程 RSS；峰值覆盖四类热更新。

| 组合 | 完整加载后 RSS MiB | 更新峰值 MiB | 无变化更新 ms | 新增100条 ms | 替换一半 GFW ms |
|---|---:|---:|---:|---:|---:|
| 默认 | 20.67 | 22.28 | 16.70 | 46.12 | 41.23 |
| 进程 jemalloc | 24.92 | 30.29 | 17.09 | 44.96 | 40.05 |
| Rust 私有 jemalloc | 22.86 | 26.35 | 13.86 | 36.78 | 41.54 |
| 双份 jemalloc | 26.14 | 31.55 | 11.42 | 36.65 | 31.42 |

## 结论

- 这份完整示例数据集上，未看到 C jemalloc 的首次加载收益：加载校验耗时与峰值 RSS 都高于默认。
- 热更新有局部改善（例如双份分配器的 GFW 变更），但完整加载和更新的进程内存更高；不能因此推荐默认开启。
- Rust 私有 jemalloc 对 C 的 Geosite 数组和 ART 不直接生效，其变化还包含 API 分配/序列化成本。进程 jemalloc 还会影响 Rust System 与 C 依赖，双份组合有两套分配器。
- 样本规模仅 173 KB / 11 份文件，不代表百万域名数据集；云端调度、动态库加载和认证都会影响时间。保留 system 默认值，更大实际列表应另测。
- 本次没有遗漏其他示例文件，也没有将未加载完整或下载失败的样本计入低内存结果。未推送。

## 复现

```sh
python3 test/benchmark-geosite-allocators.py --list /path/to/lists/gfw.list --list-dir /path/to/lists --artifacts-dir /path/to/allocator-artifacts --output /path/to/runtime.json --repeats 3 --rounds 5
python3 test/benchmark-geosite-allocators.py --load-only --list /path/to/lists/gfw.list --list-dir /path/to/lists --artifacts-dir /path/to/allocator-artifacts --output /path/to/load.json --repeats 15
```

构建制品命名及开关见 allocator-experiment-20261222.md；load-only 需要 cc 编译 test/benchmark-load-monitor.c。快照按 tag 命名，netfix.list 对应上游 netflix.list；URL 对应关系来自 examples/conf/geosite.conf。
