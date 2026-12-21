# 实验三 · PARTsim 原始调度轨迹

三个压缩包来自原始实验，每组 864 条轨迹，对应相同的 288 个任务集和三档供能。各组与原始数据包逐文件比对通过。主报告及表格复算见[上一级](../README.md)。

|编号|文件|调度方式|表 7 对应列|累计迁移次数|
|---|---|---|---|---:|
|06|AB-06-E3-rtsim.zip|原版 AB|mig|55,521|
|07|AB-07-E3-aff.zip|原核优先|aff|28,763|
|08|AB-08-E3-rebind.zip|时隙内重分配|rebind|19,417|

## 下载完整 ZIP

直接下载 [download_traces.py](https://github.com/chengdongming/PARTsim/raw/refs/heads/archive/heltec-ab-20261221/Heltec-AB-20261221/traces/download_traces.py)，在脚本所在目录打开终端。使用 Python 3.9 或更高版本，无需安装依赖。Windows 也可以用 py 代替 python。

```bash
python download_traces.py
```

脚本优先读取同目录 parts 下的本地分卷，缺少时从 GitHub 下载。每包 11 个分卷，脚本合并后自动比对 SHA-256 并检查 ZIP。默认输出到脚本目录。下载中断可重新运行，已完成的分卷会复用。只需原版时运行 `python download_traces.py 06`。如已取得完整分卷，也可使用 7-Zip 打开每组的 .001 文件。

## 核查原始数据

把三个 ZIP 解压至同一目录。三种策略各有独立子目录。按第 1 包 data/E3/results/triple.csv 中的 case 查找对应的 `random3/<case>/<策略>/trace.json.gz`。case 的五个字段依次是核心数、任务数、目标负载百分数、任务集序号、供能比百分数。每次仿真有 701 个时隙，三种策略可以按相同输入直接对照。

[SHA256SUMS](SHA256SUMS) 对应合并后的三个 ZIP。[traces.sha256](traces.sha256) 来自原始归档，覆盖 2,592 份压缩轨迹。在包含 random3 和 traces.sha256 的目录执行 `sha256sum -c traces.sha256` 即可逐份核验。

## 复核表 7 迁移次数

将 [check_migrations.py](check_migrations.py) 和合并后的三个 ZIP 放到同一目录，在该目录执行以下命令。最后一个参数指向第 1 包解压出的 AB2026 目录，按实际位置修改。

```bash
python check_migrations.py ./AB2026
```

程序直接读取压缩包，调用第 1 包的 trace_audit.py，逐个作业比较相邻有效执行片段所在的处理器核。三组共 2,592 个逐例计数均与 triple.csv 一致。
