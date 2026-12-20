# AB 三个实验的正式代码

对应《AB_三个实验结果汇总_官方与论文双表对照版》。本目录包含正式固件、仿真与复算程序、构建文件和校验清单。原始电流、串口记录、轨迹和文献表值沿用《AB_三个实验原始数据与复算.zip》，该数据包需另行提供。

## 按表查找

|报告位置|实验入口|用途|
|---|---|---|
|表 1|E1/HV3Full5/HV3Full5.ino|六种运行状态，原始五轮|
|表 2、表 3|E1/HV3BD5/HV3BD5.ino|B 组固定时长并启用 AB，D 组固定工作量并关闭 AB|
|表 4|E2/HV3E2Time/HV3E2Time.ino|独立计时，跨核取原始 D 组的 finish 字段|
|表 5 阶段 1 至 22|E2/HV3E2P22B/HV3E2P22B.ino|对应 987.csv|
|表 5 阶段 23 至 40|E2/HV3E2Fix/HV3E2Fix.ino|对应 789.csv|
|表 6、表 8|E3/campaign.py、E3/check3.py|原版、优先返回原核、同一时隙重新分配|
|表 7 和迁移减少量|E2/recalc.py、本目录的 reproduce.py|实验二测量差值乘双核六任务配置的平均事件次数|
|表 9|E3/decisions.py、E3/summary.py|原版、逐项检查、跳过末项及主机计时|
|图 1|Analysis/figure1.py|调度示意图，独立于仿真统计|
|表 A1、表 A2|本目录的 reproduce.py|取数据包内的外部参考值，用实验一的实测电流换算功率|

## 用原记录复算

在仓库的 `experiments/ab_heltec` 目录内执行。建议使用 Python 3.12，保持断言开启。输入可直接使用原始数据压缩包，也可指定已解压、包含 E1 和 Tables 的目录。输出路径请使用新目录，将命令中的 /path/to 替换为数据包所在目录。

```bash
python -m pip install -r requirements.txt
python reproduce.py "/path/to/AB_三个实验原始数据与复算.zip" output
```

复算入口 `reproduce.py` 调用 `E1/analyze.py`、`E2/recalc.py` 和 `E3/summary.py`，逐行核对表 1 至表 9。表 A1、A2 的外部参考值来自数据包，程序复算实测列和功率差。

## 开发板程序

五个工程均来自正式测量存档。Arduino IDE 一次只打开一个同名目录里的 .ino。保留同目录头文件，两份 E2Bench.h 不可互换。使用 Heltec WiFi LoRa 32 V3、双核 ESP32-S3、240 MHz、USB CDC On Boot 关闭、串口 115200。原始电流记录使用 3.3 V 排针供电。测电流期间断开 USB，先保存分析仪记录、断开分析仪供电，再接 USB 读日志。

HV3E2Time 通过串口 T 启动，复位前保存 RAM 日志。其余四个工程按一次 PRG 开始，串口 L 读取日志。启动下一次采集前请先保存上次记录，PRG 会重置实验记录。

文档 A 组对应固件 D_STAY 和 D_MOVE，B 组对应 BASE 和 PREEMPT，C 组对应 CACHE 和 AB。能耗使用原始第 1 至 5 轮。两次能耗采集共同覆盖 40 段。原始 A 组 SAME 与 CROSS 是联合采集程序的一部分，正式跨核统计不取此组。中间校验文件保留原分组编号。跨核耗时为独立计时的 10 对数据。重复采集和重新计时的结果会随运行条件变化，原始窗口定位与校验脚本针对归档文件。

## PARTsim 仿真

基线提交为 304f94a9f3ad080f260754ed038322696d195ecf。E3/reference.py 保留该版本的任务模型、GLOBAL-AB 在线调度与独立校验函数。构建脚本自动运行 E3/prepare_native.py，将 227 个依赖文件复制到 E3/native。脚本按 SHA256SUMS 校验仓库中的源码，版本不匹配时用 Git 读取基线提交。若浅克隆缺少该提交，请运行 `git fetch origin 304f94a9f3ad080f260754ed038322696d195ecf` 后重试。构建和打补丁只在实验目录内进行。其他调度器源码中有链接依赖，实验入口只运行指定的 AB 模式。两类优化分别作用于原版，未叠加。

在 Linux 或 WSL 的新副本中运行，路径避免空格。需要 GNU Make、g++、patch、Python 3 开发头及匹配的 python3-config --embed，Python 依赖见本目录的 requirements.txt。以下命令从 `experiments/ab_heltec` 执行。

```bash
bash E3/run_all.sh
python reproduce.py "/path/to/AB_三个实验原始数据与复算.zip" new_output --simulation E3
```

第一条命令编译并运行仿真，第二条命令将新的仿真结果与归档的开发板数据合并复算。主机计时随计算机和运行环境变化。

- 仅编译时执行 `bash E3/run_all.sh --build-only`。GNU Make 分别应用四个补丁，生成原版、两种迁移策略、两种决策策略和主机计时程序。
- `E3/campaign.py` 为 288 个任务集各生成三档供能，共 864 组输入。三种迁移方案的轨迹写入 `E3/native/random3`。`E3/check3.py` 核对调度轨迹并将逐组结果写入 `E3/results/triple.csv`。其中 priority 记录按就绪排名判定的抢占次数。
- `E3/decisions.py` 比较两种决策策略并测量主机耗时。`E3/summary.py` 汇总 `E3/result` 中的 cases.csv、limit.csv 和 host.csv，生成 summary.csv。表 7 按 701 次决策估算开发板开销，表 9 使用主机计时结果。

## 单独校验与绘图

在本目录执行 `python E3/prepare_native.py`，再运行 `sha256sum -c SHA256SUMS` 可校验全部源码。在解压后的数据包 E3/raw 目录中执行 `python /path/to/experiments/ab_heltec/E3/check3.py` 可复核归档轨迹。该操作会写入代码目录中的 E3/results，请与新仿真分开保存。

运行 `python Analysis/figure1.py` 可生成图 1 的 PNG 和 PDF 文件。绘图另需 matplotlib、fonttools 及 Linux 下的 Noto Serif CJK 字体。
