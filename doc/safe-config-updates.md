# WebUI 配置保存和测试

> English version: [safe-config-updates_en.md](safe-config-updates_en.md)

配置文件 API 只允许访问主配置目录内的普通文件：路径规范化后检查目录边界，拒绝 `..` 路径组件及指向目录外的符号链接。目录外的 include 仍可由 SmartDNS 加载，但不能通过此 API 编辑。

保存流程在后端串行执行：

1. 将候选内容保存到配置目录外的私有临时文件，避免被 conf-file 通配符匹配。
2. 使用当前运行的 SmartDNS 可执行文件校验完整主配置。插件通过 `-t --internal-check-config-file <原文件> --internal-check-config-content <候选文件>` 并设置 `SMARTDNS_INTERNAL_CONFIG_CHECK=1` 调用内部校验；只替换读取内容，保留原有文件名、相对路径、include、通配符及分组语义。候选文件必须被主配置实际引用。
3. 校验失败（包括未识别配置警告）、进程启动失败或超过 30 秒时，保留正式配置。校验期间发现目标文件被外部修改时也拒绝保存。
4. 校验通过后，在目标目录创建临时文件、完整写入、保留已有所有者/组/权限、同步文件，再原子替换并同步目录。Geosite 保存也使用相同的原子写入方式。

内部配置校验选项不在 `-h` 中显示，只能与 `-t` 和 `SMARTDNS_INTERNAL_CONFIG_CHECK=1` 一起使用；运行服务时不启用内容替换。前端不再依赖“先覆盖、后校验”。

## 部署要求

SmartDNS 主程序与 UI 插件需要一起升级。请挂载配置目录；单个文件 bind mount 无法进行原子替换时会明确报错，并保留旧文件。不会回退到截断原文件。

原子写入保护读者不看到半份文件；不承诺协调其他进程对其他配置文件的修改。目录同步失败可能发生在替换已完成之后，此时错误会明确说明文件已保存。

## 回归测试

```sh
make -j4 USE_SYSTEM_LIBS=1
cd plugin/smartdns-ui
cargo build --features build-release
SMARTDNS_TEST_BINARY="$(realpath ../../src/smartdns)" cargo test --features build-release --test config_storage
python3 tests/config_api.py ../../src/smartdns target/debug/libsmartdns_ui.so
```

配置 API 集成测试需要 Python 3，仅监听本机临时端口，使用独立目录和测试账户，并在结束时停止服务。默认临时目录为当前目录，可通过 `SMARTDNS_TEST_TMPDIR` 环境变量指定。完整 C 测试集另用 `make -C test test EXTRA_LDFLAGS=-lcurl` 运行。
