# Heltec V3 实验存档 · 2026-12-23 至 12-25

[下载结果、日志、固件和复算代码 results.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/results.zip) · [六任务标定表](estimates.csv) · [前一期存档](https://github.com/chengdongming/PARTsim/tree/archive/heltec-ab-20261221/Heltec-AB-20261221)

## 数据索引

|目录|测量内容|对应原始电流文件|
|---|---|---|
|7894|第一阶段实验二早期方案，HV3SCHED-V2.1，五组各五轮，含 AB、AN|7894.csv|
|7412|第二阶段实验二，P22PAIR1 调度与决策配对测量|7412.csv|
|9632|P22OPS1 唤醒、暂停恢复、跨核续算开销|9632.csv|
|recheck|TIME22 计时复核，CHECKH、CHECKP 能耗复核，含三份工作簿|1236.csv、7452.csv|
|HV3C100、HV3Slot100|每作业 100 次调用的连续执行与实际时隙标定，含串口记录|仅计时|
|9874|E100V1 六任务动态能耗标定，5 轮共 75 段|9874.csv|

7894 的任务配置早于本次标定。新的九配置 AB、AN 正式对比尚未开展。9632 第 12 段存在采样间隔异常，保留原始五轮及敏感性分析，详见该目录的结果说明。复核数据独立保存。

9874/serial.txt 是依据串口输出整理的记录。实测空闲基线按轮内线性插值，标称 3.30 V，1 ms 时隙。表中 C 为每作业的时隙数，mean_slot_uJ 为相对空闲的平均增量，包含派发成本，双核并发可能重复计入公共开销。该均值不能作为最坏情况上界。供能预算由软件设置，未测量太阳能输入。

## 恢复全部数据

在空目录保存 [download.py](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/download.py)，使用 Python 3.9 或更新版本执行 `python download.py`。脚本下载约 98 MiB，按 [SHA256SUMS](SHA256SUMS) 校验附件，合并分卷，解压至新目录 restored，再校验结果包内容及 6 份原始 CSV。已下载的附件可放在脚本同目录。为防覆盖，运行前请确认不存在 restored 目录。

复算本次标定时，在 restored/9874 中先把 E100_results 改名保留，再运行 `python analyze.py serial.txt 9874.csv`。复核实验在 restored/recheck 中分别运行 `python verify.py full.txt`、`python verify.py H.txt 1236.csv` 和 `python verify.py P.txt 7452.csv`。

## 原始采样附件

同一行的分卷按编号顺序拼接后解压。

- [7894.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/7894.zip)

- [7412.zip.00](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/7412.zip.00) · [7412.zip.01](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/7412.zip.01) · [7412.zip.02](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/7412.zip.02)

- [9632.zip.00](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9632.zip.00) · [9632.zip.01](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9632.zip.01)

- [1236.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/1236.zip)

- [7452.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/7452.zip)

- [9874.zip.00](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9874.zip.00) · [9874.zip.01](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9874.zip.01) · [9874.zip.02](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9874.zip.02) · [9874.zip.03](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/9874.zip.03)
