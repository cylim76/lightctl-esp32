# 网关接手指南

1. 本 repo 是 ESP32-C6 独立网关。有机器人接口改动时查看 [xiaozhi-esp32](https://github.com/cylim76/xiaozhi-esp32)，按需为各仓单独记 SHA。读 [AGENTS](../AGENTS.md)、[README](../README.md)、[STATUS](STATUS.md)、[INDEX](INDEX.md)。
2. 按 [环境与同步](CLOUD_ENVIRONMENT.md) 检查工作树、远端和工具链。用 ESP-IDF 5.5.4，运行源码检查，再独立构建 Stage 5、FULL。布局、接口和兼容规则在原有 [文档](README.md)。
3. 保留 Zigbee 映射确认、分区布局、旧设置和队列语义。查 [排障](TROUBLESHOOTING.md) 后再改重试、轮询、NVS 或配网。全关/全开是三路目标，不全局清队列。
4. 云端可做模拟/构建；硬件回归依授权的本地串口和设备。不能从 Git 还原现场状态、串口原始记录或历史对话的全部内容。按 [测试计划](testing/TEST_PLAN.md) 为当前选择的版本记证据。
