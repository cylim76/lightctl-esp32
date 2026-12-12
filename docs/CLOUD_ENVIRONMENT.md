# 网关在 Codex Cloud 开发

两个仓库共用拟建的专用环境 `Xiaozhi-Lightctl-ESP32`，SDK 和工具缓存分开。通用 [环境配置、Install script、Start skill 与验收提示](https://github.com/cylim76/xiaozhi-esp32/blob/main/docs/CLOUD_ENVIRONMENT.md) 由机器人主仓统一维护。该链接在两仓知识文档落入 main 后生效。

本仓库只激活 ESP-IDF **v5.5.4**，target 为 `esp32c6`。已固定 Zigbee 2.0.5、mDNS 1.14.1。依赖详见 [manifest](../main/idf_component.yml) 和 [lock](../dependencies.lock)。构建可能按变体重写本地 lock，提交前核对差异；切换变体需要避免并发写同一源码 checkout 的生成配置。

~~~sh
# 在 lightctl-esp32 根目录及网关 SDK 终端
idf.py --version
idf.py -B build-stage5 -D IDF_TARGET=esp32c6 -D LIGHTGW_STAGE=5 build
idf.py -B build-full -D IDF_TARGET=esp32c6 -D LIGHTGW_VARIANT=FULL build
python tests/test_rf433_contract.py
python tests/test_web_polling_contract.py
node tests/check_web_js.js
~~~

完整检查用 [quality 工作流](../.github/workflows/quality.yml) 和 [构建指南](guides/BUILD.md)。Windows 开独立 ESP-IDF 5.5.4 终端，用仓库已有的 `build-stage5.bat`、`build-full.bat` 或同样的 `idf.py` 参数。串口、烧录和 Router 转换见 [本地指南](guides/FLASH.md)，执行前复核设备和授权。

当前迁移任务云主机启动失败，未能在专用环境运行上述命令；已有 GitHub Actions 结果见 [STATUS](STATUS.md)。
