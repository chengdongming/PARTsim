# Heltec V3 双核调度实验归档 · 2027-01-02

Heltec_FourTraces.pdf 与 docx 为六页报告。Heltec_Data.zip 含四组处理数据、板端代码、S95/S99 和人工波动的串口日志及复核脚本。conditions.csv 为 72 个条件的统计，windows.csv 为 360 个活动窗口，checks.csv 为重复性与敏感性分析。解压后在 Data 目录运行 python summary.py 可用已归档明细重算四组对比。环境为 Python 3.12、pandas 2、numpy、scipy。

## 原始数据

下载本目录 raw 文件夹、sources.csv 和 restore.py，在本目录运行 python restore.py。脚本将分卷还原为四份逐毫秒电流原件并核验 SHA-256。恒定组使用 1587.csv。S95 使用 qaz.csv。S99 使用 QWEDD.csv 首轮与 qwazx.csv 后四轮。QWEDD.csv 尾部的中断记录完整保留，不计入正式统计。

在 Data/s95check 和 Data/S99check 中分别执行 python reference.py 和 python analyze.py /path/to/restored serial.txt。在 S99check 内运行 python compare.py 可将本组与 previous 中的历史快照对比。原始太阳辐照度来源为 Mol 与 Heusinkveld，https://doi.org/10.25592/uhhfdm.10273 。Data/screen.py 为 Linux 筛选脚本，需要 libnetcdf.so.22 与原始 16 个逐秒 nc 文件。

人工波动组原始分卷沿用 [2026-12-31 归档](https://github.com/chengdongming/PARTsim/tree/archive/heltec-ab-20261231/Heltec-AB-20261231)。四组按相同 60 秒窗口比较。

## 恒定供能组复核

1587.csv 共 9,647,250 个采样点，分为 28 个 gzip 分卷。在本目录执行 python restore.py 后，保留 Heltec_Data.zip，运行 python verify_flat.py 可复核 90 个活动段与 10 个空闲段。脚本使用 pandas 和 numpy。恒定组 flat_groups.csv 的 start_ms 指 90 秒段的起点，需再加 15,000 个采样点，取接下来 60,000 点的均值。3.30 V 恒压下的整板能量由电流均值换算。

按分段表原有起点复算，100 个窗口的均值和能量均与归档一致。独立使用 12 mA 阈值识别标记结束位置，并把串口偏移四舍五入到毫秒时，83 段起点一致，17 段相差 1 个采样点。重新截取后，单段能量最大绝对变化为 0.000127 J。归档保留原统计起点。
