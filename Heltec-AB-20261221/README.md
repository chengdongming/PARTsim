# Heltec WiFi LoRa 32 V3 | AB 调度实验 · 2026-12-21

解压后报告见 report/AB.pdf 和 AB.docx。tables 保存正文表 1 至表 8 及两张附录表。表 A1 的睡眠电流在报告中跨列显示，CSV 只记一次。代码和结果在第 1 包，完整复算还需第 2 至 5 包。

## 下载和复算

只查看报告和代码可下载第 1 包。复算全部表格使用第 1 至 5 包。逐时隙核查实验三可另取[第 6 至 8 包原始轨迹](traces/README.md)。[下载 SHA-256 清单](SHA256SUMS)。

归档验证已通过。五包合并后，304 个文件通过校验，复算生成的 8 张正文表和 2 张附录表与归档 CSV 逐字节一致。


|压缩包|内容|用途|
|---|---|---|
|[AB-01-Code-Results.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/AB-01-Code-Results.zip)|报告、表格、六套 Arduino 工程、PARTsim 源码子集、复算程序、仿真输入和逐例结果、附录对照数据|查看结论、编译、重跑仿真|
|[AB-02-E1-States.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/AB-02-E1-States.zip)|data/E1/1A，HV3Full5 电流及串口转录|表 1 和附录，六种工作状态|
|[AB-03-E1-Work.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/AB-03-E1-Work.zip)|data/E1/1BD，HV3BD5 电流及串口记录|表 2 固定时间运行 AB，表 3 固定工作量关闭 AB|
|[AB-04-E2.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/AB-04-E2.zip)|data/E2，HV3E2Time 计时，HV3E2P22B 对应 987.csv，HV3E2Fix 对应 789.csv，配套串口记录|表 4、5，表 6、7 的单次开销|
|[AB-05-E3.zip](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/AB-05-E3.zip)|data/E3/753.csv，HV3AB3 三种决策方式的完整电流记录|表 8 的整板能耗|

保留正式测量所用的原文件。调试固件、其他负载的复测、旧稿、编译产物未收入。前五个压缩包均从 AB2026 目录开始。解压至同一位置，合并同名目录。第 2 至 4 包使用 ZIP 的 BZIP2 压缩方式，推荐 7-Zip、WinRAR 或 Python。

## 用归档数据复算

在前五个 ZIP 所在目录打开终端，使用 Python 3.12 和全新输出目录。第一行解压全部五包，已解压时跳过。Windows 可将 python 换成 py。

```bash
python -c "import pathlib,zipfile; [zipfile.ZipFile(f).extractall('.') for f in pathlib.Path('.').glob('AB-0[1-5]-*.zip')]"
cd AB2026
python verify.py
python -m pip install -r requirements.txt
python code/reproduce.py data output
```

verify.py 逐文件验证 SHA-256。复算程序从电流、串口以及仿真逐例记录计算各表，逐行核对显示值。附录外部数据沿用 data/Tables，来源见报告。output/all6 单独列出实验三所有轮次的窗口、配对和汇总。不要使用 Python 的 -O 选项，以免关闭断言。

## 统计口径

- 实验二的计时和能耗独立采集。表 4 跨核取原始 D 组完成时间。表 5 使用原始第 1 至 5 轮，阶段 1 至 22 和 23 至 40 按序号合并。跨核、抢占、AB 决策分别对应 D_STAY 与 D_MOVE、BASE 与 PREEMPT、CACHE 与 AB。差值按处理组减对照组计算。
- 实验三使用 288 个任务集，每个任务集按三档供能运行，共 864 个输入，每次仿真 701 个时隙。表 6 取双核六任务的 288 个输入。表 7 统计全部输入的迁移次数，时间和能耗按双核 576 个输入的平均次数乘以实验二未舍入的单次差值估算。
- 表 8 使用全部输入的比较次数和主机计时。开发板测量每段中央 60 秒的整板能耗，按 3.3 V 换算后除以 86,400 次回放。末轮等待期电流漂移，报告按前五轮配对计算，原始记录保留全部六轮。两种节省量均按原版减优化版计算。

## 重跑实验

在 Arduino IDE 中分别打开 code/E1、E2、E3 下同名工程的 .ino，保留各自的头文件。开发板使用双核 ESP32-S3，240 MHz，USB CDC On Boot 关闭，串口 115200。HV3E2Time 用 T 计时，复位前保存日志。实验一和实验二的能耗工程用 PRG 启动，完成后用 L 读取记录。实验三的 HV3AB3 自检与采集步骤见 code/E3/board.txt。沿用分析仪单独供电的接法，测量时断开 USB。

仿真源自 chengdongming/PARTsim 提交 304f94a9f3ad080f260754ed038322696d195ecf。在新的解压副本中使用 Linux 或 WSL、GNU Make、g++、patch、Python 开发头文件和匹配的 python3-config --embed。在 AB2026 下执行以下命令。

```bash
bash code/E3/run_all.sh
python code/reproduce.py data new_output --simulation code/E3
```

campaign.py 生成任务集与供能，native/random3 保存新轨迹，results/triple.csv 汇总核心分配，result 目录保存决策比较和主机计时。重新计时受运行环境影响。prepare.py 可在重跑后用新轨迹和归档任务参数生成 HV3AB3/Inputs.rebuilt.h，原始 Inputs.h 已随工程提供。
