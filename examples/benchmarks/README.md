# 分配器与完整 Geosite 加载基准

`allocator-geosite.conf.in` 是模板，不能原样作为配置启动。由 `test/benchmark-geosite-allocators.py` 展开临时路径和端口。

数据源与集合来自 `examples/conf/geosite.conf` 的全部 11 份文件。先把它们下载为按 tag 命名的本地 `.list` 快照；脚本在全部文件解析和规则重放完成后才测量，不把网络下载时间混入。

完整参数、数据清单、校验值及实验结果见 [报告](../../doc/geosite-allocator-experiment.md)。现有生产配置不会被修改。
