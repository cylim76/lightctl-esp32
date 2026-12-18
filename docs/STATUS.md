# 当前状态

核对日期 2026-12-18（Asia/Shanghai）。当前固件系列 0.12.1；上一次硬件资料核对基线 [dac7e89](https://github.com/cylim76/lightctl-esp32/commit/dac7e89c48d0d25b9e6754e11c33386670b9c675)。

- 已合入：Wi‑Fi 试连后落盘、BOOT 配网；RF433 单键开关、按端点最新手动目标、页内反馈；随后加入 LG 采集核对。
- [基线 CI](https://github.com/cylim76/lightctl-esp32/actions/runs/48297486991) 5 项成功（源码、Stage 5、FULL、C 测试镜像、QEMU）。[队列版本 CI](https://github.com/cylim76/lightctl-esp32/actions/runs/48256937703) 同为 5 项成功。实测证据范围看 [硬件记录](testing/HARDWARE_TEST_RECORD.md)。
- 最新核对的 GitHub Release `v0.12.1-full-65fa206` 带 FULL 附件，对应较早提交。源码合入不会自动变更这个 Release 或硬件已刷版本。
- 待现场验证：实体 RF433 快速连按、现场拥堵、换 Wi‑Fi 保护旧设置、各红外动作与实际空调联动；现场已刷 SHA 未确认。机器人快速等待尚未覆盖网关三个新终态，详见 [接口文档](guides/LOCAL_CONTROL_API.md)。下一步见 [路线图](ROADMAP.md)。

- 2026-12-18：优化登录后首页与 Wi-Fi 重连，增加登录页局域网软重启。Windows 本地 FULL 构建并通过烧录校验，串口观察到正常资源采样与照明端点回读。网页重启与登录峰值仍待同网段客户端复测。
