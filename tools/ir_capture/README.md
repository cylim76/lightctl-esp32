# LG 遥控器红外采集工具

在备用 ESP32-C6 上运行的接收程序。GPIO19 采集低电平有效的解调时序，经串口输出到电脑。从收到第一个 MARK 开始，记录一次按键中的全部脉冲和小于 150 ms 的帧间隔。载波已经由接收头解调，采集结果不包含实测载波频率。

## 接线

断电后连接接收头 OUT → GPIO19、GND → GND。仅在模块支持 3.3 V 供电时将 VCC 接至 3V3。需要 5 V 供电的模块须确认 OUT 电平，5 V 信号需转换后再接 GPIO。采集只需要接收头。

## 构建、烧录和采集

在仓库根目录运行。以下示例使用 COM12，烧录前确认串口属于备用板。烧入采集程序会替换板上现有固件和分区表。

```bat
call load-idf-env.bat
idf.py -C tools\ir_capture build
idf.py -C tools\ir_capture -p COM12 flash
if not exist local-backups mkdir local-backups
python tools\ir_capture\listen.py COM12 local-backups\lg-ir-session.jsonl
```

串口输出 `IR_CAPTURE_READY gpio=19 idle_level=1` 后可以测试。每个动作轻按一次，间隔至少一秒，记录遥控器变化前后的模式、温度、风速及屏幕图标。调整起始条件时可用手遮住遥控发射口，避免把准备操作混入采集。按 Ctrl+C 结束，原始文件逐次保存。

归档时将有明确按键和起始条件的样本从本地会话单独整理到 [红外备份目录](../../hardware_backups/ir/)。实验样本与既有开关机码分别保存，保留相邻的不同设定以判断哪些按键发送完整状态。仅收到波形不能确认空调已执行。
