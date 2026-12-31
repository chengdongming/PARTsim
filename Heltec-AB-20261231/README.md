# Heltec V3 双核调度与波动供能实验

[Word 报告](Heltec_V3_Wave.docx) · [PDF 报告](Heltec_V3_Wave.pdf) · [实验数据、日志、固件及分析脚本](Heltec_Wave_Data.zip) · [原始电流分卷](raw/) · [文件校验表](SHA256SUMS)

对照取自 [恒定组 v2 归档](https://github.com/chengdongming/PARTsim/tree/11232bd46a7e111e1d9d7e65b3ff10b2e240fb41)。两种算法均通过 FreeRTOS 应用层中间件运行。分析仪提供 3.30 V 恒压。软件动态预算在中间 60 s 依次经过均值的 100%、120%、100%、80%、100%，各节点间隔 15 s。各配置预算总量与恒定组一致。

五轮共保留 90 个活动段和 10 个空闲段。首次第三轮中断的原始记录保留，统计时采用完整补测。所有 810 万个活动时隙均按时结束。60% 负载、100% 平均供能下，每个 60 s 窗口 AB 的违期从 502 降至 18，AN 从 360 降至 16。80% 平均供能时，三档负载下两种算法的违期均增加。

## 复现

下载本目录后运行以下命令。也可只下载数据 ZIP，解压后在 Wave5 内执行 python restore_raw.py --download 获取四份原始记录，此时下方的 ../restored 改为 restored。

```sh
sha256sum -c SHA256SUMS
python restore_raw.py
python -m zipfile -e Heltec_Wave_Data.zip .
cd Wave5
python -m pip install -r requirements.txt
python analyze.py ../restored
python phases.py
```

[还原脚本](restore_raw.py) 顺序拼接 27 个 gzip 分卷，解压后逐份核对 SHA-256。四份原始 CSV 共 475,518,551 字节。Wave5/results/sources.csv 保存校验值，segments.csv 保存来源与采样位置。phase_replay.csv 来自逻辑回放，其余记录的字段说明见压缩包内 README.md。
