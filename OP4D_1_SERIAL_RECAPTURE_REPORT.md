---
AIGC:
    Label: "1"
    ContentProducer: 001191440300708461136T1XGW3
    ProduceID: 0c529165622f080755a529d719c94f7e_6dfc88ffe72d11f184bd52540072b1e8
    ReservedCode1: CMsNwLYfItij9uZObk4C7exq2AwqvMYUgaY9SeQJwtSwGNLxHKHKN1d45UyejhQ4Obid7xORy6xB/1Mi4lPF70RC/HUfSCMgdMGunoD4DQulaqmO5+8XYwR83NmzIHWA5YHwO0sLiG3XivcULdlqk0YcGk1kRfCzJ+w5cBmtxBrR9YcyGk3NQfnrBoU=
    ContentPropagator: 001191440300708461136T1XGW3
    PropagateID: 0c529165622f080755a529d719c94f7e_6dfc88ffe72d11f184bd52540072b1e8
    ReservedCode2: CMsNwLYfItij9uZObk4C7exq2AwqvMYUgaY9SeQJwtSwGNLxHKHKN1d45UyejhQ4Obid7xORy6xB/1Mi4lPF70RC/HUfSCMgdMGunoD4DQulaqmO5+8XYwR83NmzIHWA5YHwO0sLiG3XivcULdlqk0YcGk1kRfCzJ+w5cBmtxBrR9YcyGk3NQfnrBoU=
---

# OP-4D.1 串口只读复采报告（WSL 直连 /dev/ttyACM0）

- 采集日期：2026-11-23
- 采集方式：WSL 内 `stty 921600 cs8 raw -hupcl clocal` + `cat /dev/ttyACM0`，只收不发
- 采集时长：90 s（timeout 90，cat_rc=124 为预期超时退出）
- 落盘字节：5452 B / 122 行
- 日志路径：`/home/hqb/projects/esp32-voice-ai/OP4D_1_SERIAL_CAPTURE.log`
- 无复位证据：全程 0 条 boot / rst / ets 关键字，首行为 `[NET] connecting to server 192.168.0.4:8888`，设备保持原运行态
- 采集期间用户对着麦克风说话，产生 1 次完整 SPEAK→END 闭环

---

## 一、核心结论（与 OP-4D.0 的 R1 直接相关）

### 1. DMA 读取几乎全部处于 INVALID_STATE 粘滞态

| 报告时刻 | ok | timeout | inv_state | ovf | samples | dc |
|---|---|---|---|---|---|---|
| T+0（≈328 s 运行时刻） | 2 | 4411 | 6481 | 6481 | 4 294 656 | 1309 |
| T+30 s | 2 | 4930 | 7133 | 7133 | 4 687 616 | 1315 |
| T+60 s | 2 | 5291 | 7712 | 7712 | 5 086 208 | 1318 |

- `_statReadOk` 全程恒为 2：整个设备运行期仅 2 次返回 `ESP_OK && got>0`。
- `_statInvalidState` 累计 7712 次，`_statTimeout` 5291 次；`ovf == inv_state` 完全同步（源码 `mic_adc.cpp:250-257` 中二者同时自增）。
- 关键：`mic_adc.cpp:266` 只在 `got==0` 时 return，因此 **INVALID_STATE 但 got>0 的数据仍被当作有效样本处理**，这是 samples 仍在增长的原因。

### 2. ADC 有效样本率仅为名义值的约 26%

统计打印周期 `MIC_DMA_STAT_LOG_MS = 30000`（`mic_adc.h:109`），故三次报告间隔恰为 30 s：

- 增量 1：(4 687 616 − 4 294 656) / 30 = **13 098.7 samples/s**
- 增量 2：(5 086 208 − 4 687 616) / 30 = **13 286.4 samples/s**
- 全程均值：4 294 656 / ≈328 s = **13 093 samples/s**

对照配置 `fs=50000`，实际交付率约为名义值的 **26.1%–26.6%**，且三次测量高度一致（波动 <1.5%），说明不是随机丢包，而是稳定的结构性欠采样。

### 3. 时基压缩根因闭环

- 驱动层：ADC 名义 50 kHz，实际仅有约 13.1 k 样本/秒进入 `processSample()`。
- `processSample()` 仍按 `phaseStep=20971`（针对 50 kHz 输入设计，`20971/65536×50000≈15999.6`）做 50k→16k 抽取，因此输出 PCM 实际速率仅约 **4.2 k/s**，而下游按 16 kHz 解读 → PCM 时长被压缩约 0.26×。
- VAD 侧：`energy_vad.cpp` 静音计时使用 `millis()` 真实时间，与 PCM 时基解耦。
- 二者叠加即 OP-4D.0 中 R1（生效 silenceMs 与 700 ms 不符）的物理根因：**不是 VAD 计时错，而是音频数据比真实时间"少"了约 3.8 倍**。

## 二、VAD 事件（本次成功捕获 1 次完整闭环）

```
[vad] candidate start rms=573 threshold=400
[vad] candidate start rms=584 threshold=400
[vad] candidate start rms=445 threshold=400
[vad] candidate start rms=408 threshold=400
[vad] candidate start rms=846 threshold=400
[vad] candidate start rms=466 threshold=400
[vad] candidate start rms=825 threshold=400
[vad] SPEAK rms=738 start=400 end=240
[mic] SEND chunk=1600 samples=1600 bytes=3200
[mic] SENT total=11200 B
[mic_diag] rms=65 peak=406 dc=1314 thresh=400 endThresh=240 state=1
[vad] END rms=68 silence=700ms
[mic] SEND tail=1474 samples=1474 bytes=2948
```

- `silence=700ms` 为固件默认值打印，NVS 中无 `vad_sil` 项（启动日志仅 `vad_rms=400`），**R4（vad_sil 零校验）在本次未触发，生效值就是默认 700 ms**。
- 本次 SPEAK→END 的时长表现正常，说明在"单次短话"场景下时基压缩尚不足以破坏 VAD 状态机；破坏发生在 PCM 数据侧（送给 Whisper 的音频），与 OP-4B.1B「T2 三段录音 Whisper 全错」一致。

## 三、网络侧同时存在的独立问题

- 全程 `[NET] server disconnected` → `reconnect in 3s` 反复出现约 12 轮，节奏约 4–8 s 一次。
- 会话尾包发送失败：
```
[339220][E][WiFiClient.cpp:429] write(): fail on fd 49, errno: 104, "Connection reset by peer"
[tcp] write failed: 0/10 bytes
[mic] SEND tail FAILED, abandoning session
```
- 说明 PC 侧语音服务连接不稳定，`tail` 阶段被对端 RST。这会独立造成"录音提前收尾 / 尾部数据丢失"，与 OP-4B.1 的 T2 两段录音提前收尾属同一现象族，需在 OP-4D 之后单独处理。

## 四、稳态环境指标（可用于判定阈值的合理性）

- 底噪 rms 稳定在 59–129，`endThresh=240` 有约 2 倍以上余量，**安静环境不会误触发 END**，OP-4D.0 中 R2（底噪与 endThreshold 同量级）被本次数据进一步弱化。
- `dc` 稳定在 1302–1362（一次跳变 1457），偏置稳定。
- `peak` 常规 400–550，偶发 1170：单样本峰值频繁超过 `thresh=400`，但 rms 仍在 60–130，证实判据使用块 rms 而非逐样本 |x|，**不会因单点尖峰误启 SPEAK**（此前"peak 超阈值"疑点排除）。

## 五、剩余未知项

| 编号 | 未知项 | 现状 |
|---|---|---|
| U1 | f_PCM 实际输出率 | 固件无该计数打印，需 OP-4D.2 增加打印或用 SENT 字节数/时长反推 |
| U2 | `processSample` 取出率与 Ring 满溢丢弃量 | `discardMicSamples()` 无计数，需加打印 |
| U3 | INVALID_STATE 粘滞的触发条件 | 仅 2 次 ok，疑与 ADC 连续模式 + ring 从未被正确 drain 有关，需 OP-4D.2 定向上报 |

## 六、本次采集安全边界

- 全程只读：未发送任何字节、未拉 DTR/RTS（`-hupcl clocal`，且以 cat 方式打开不触发 modem 控制线拉低）、未复位、未烧录、未改 NVS/源码。
- 已核实设备无复位：122 行日志中无启动序列，`[NET] server connected` 之后直接进入运行态日志。
*（内容由AI生成，仅供参考）*
