# Heltec V3 双核调度实验归档 · 2027-01-02

Heltec_FourTraces.pdf 与 docx 为六页报告。Heltec_Data.zip 含四组处理数据、板端代码、S95/S99 和人工波动的串口日志及复核脚本。conditions.csv 为 72 个条件的统计，windows.csv 为 360 个活动窗口，checks.csv 为重复性与敏感性分析。解压后在 Data 目录运行 python summary.py 可用已归档明细重算四组对比。环境为 Python 3.12、pandas 2、numpy、scipy。

## 原始数据

下载本目录 raw 文件夹、sources.csv 和 restore.py，在本目录运行 python restore.py。脚本将分卷还原为三份逐毫秒电流原件并核验 SHA-256。S95 使用 qaz.csv。S99 使用 QWEDD.csv 首轮与 qwazx.csv 后四轮。QWEDD.csv 尾部的中断记录完整保留，不计入正式统计。

在 Data/s95check 和 Data/S99check 中分别执行 python reference.py 和 python analyze.py /path/to/restored serial.txt。在 S99check 内运行 python compare.py 可将本组与 previous 中的历史快照对比。原始太阳辐照度来源为 Mol 与 Heusinkveld，https://doi.org/10.25592/uhhfdm.10273 。Data/screen.py 为 Linux 筛选脚本，需要 libnetcdf.so.22 与原始 16 个逐秒 nc 文件。

人工波动组原始分卷沿用 [2026-12-31 归档](https://github.com/chengdongming/PARTsim/tree/archive/heltec-ab-20261231/Heltec-AB-20261231)，恒定组沿用此前的九配置明细。四组按相同 60 秒窗口比较。旧版原始电流文件未重复打包。
