# SmartEnvWeb —— 实验七 固件（Keil 路线）

STM32F407ZET6 + ILI9341 + 板载 DHT11，CubeMX 骨架沿用实验六，Keil MDK / ARM Compiler 5 编译通过：
**0 Error / 0 Warning**，Code ≈ 12.1 KB、RO-data 14.3 KB、RW 116 B、ZI 2.7 KB，产物 `MDK-ARM/SmartEnvWeb/SmartEnvWeb.hex`。

本工程只负责**设备侧**：保留本地显示与采集，新增 `ENV/ERR/ACK/TIME` 文本上报与 0xFF 重同步。
上位机与网页在 `../pc/`。

---

## 1. 与实验六的差异（只列改动）

| 文件 | 改动 |
|---|---|
| `Core/Inc/app_report.h`、`Core/Src/app_report.c` | **新增**。512 字节环形缓冲 + 单字节中断发送，组 `ENV/ERR/ACK/TIME` 文本；DHT11 每次更新触发一条上报 |
| `Core/Src/app_uart.c`、`Core/Inc/app_uart.h` | **改造**。删除"逐字节回二进制计数"，改为：0xFF → 清半包 + 回 `ACK,<n>`；收满 7 字节 → 合法回 `TIME,OK`、非法回 `TIME,INVALID` |
| `Core/Src/main.c` | 增加 `AppReport_Init()` 与主循环 `AppReport_Task()`；`HAL_UART_TxCpltCallback` 在 `app_report.c` |
| `MDK-ARM/SmartEnvWeb.uvprojx` | 工程改名、输出目录 `SmartEnvWeb\`、源文件加入 `app_report.c` |
| `tools/pc_set_time.py` | 改为新协议（0xFF 探测 + 文本应答），带 `--invalid` 用于 T6 |

**未改动**：`main.c` 的时钟树/FSMC/USART1/TIM6/TIM7/GPIO 配置、`lcd.c`、`lcdfont.h`、`dht11.c`、`seg.c`、
`app_time.c`、`app_display.c`、`.ioc` 全部外设配置。

## 2. 上报发送机制（为什么不阻塞）

```
DHT11 状态更新 → AppReport_Task 组一条文本进环形缓冲 → 立即返回
                                   ↓
              缓冲非空且上一字节已发完 → HAL_UART_Transmit_IT(1 字节)
                                   ↓
              HAL_UART_TxCpltCallback → 清忙标志 → 主循环续下一字节
```

- 发送全链路**不调用** `HAL_UART_Transmit`（阻塞版），因此电脑断线、上位机关闭都不会卡住主循环。
- 缓冲满时丢弃**最旧**字节并计入 `AppReport_Dropped()`；`AppReport_Sent()` 记录已发字节数，便于排查。
- 单字节中断方式在 115200 下（约 87 µs/字节）对 2.1 s 一条、约 30 字节的负载余量充足。

## 3. 上行文本格式

```
ENV,<序号>,<温度x10>,<湿度x10>,<状态码>,<hh:mm:ss>\r\n     ENV,1490,208,630,0,13:02:22
ERR,<状态码>,<连续失败次数>\r\n                            ERR,1,3
ACK,<累计处理字节计数 0..255>\r\n                          ACK,17
TIME,OK\r\n  /  TIME,INVALID\r\n
```

状态码：`0 正常 / 1 超时 / 2 脉宽越界 / 3 校验错`。

## 4. 关键配置（与实验六一致，未改）

| 资源 | 配置 |
|---|---|
| HSE / PLL | 8 MHz → SYSCLK 168 MHz，APB1 定时器 84 MHz |
| USART1 PA9/PA10 | 115200 8N1，无流控，NVIC 优先级 5；PA9 发送、PA10 接收 |
| TIM6 / TIM7 | 1 Hz 走时 / 1 kHz 数码管扫描 |
| FSMC NE4+A6 / NE3 | LCD 命令 `0x6C000000`、数据 `0x6C000080`；数码管 `0x68000000` |
| PC13 | 板载 DHT11，双边沿 EXTI + DWT 测脉宽 |
| PE0/PE1/PE2 | 调时/分/秒，上拉输入 + 下降沿 EXTI |

## 5. 编译与下载

1. 打开 `MDK-ARM/SmartEnvWeb.uvprojx`，F7 编译。
2. Options for Target → Debug 选 **CMSIS-DAP / SW**；Flash Download 选 STM32F4 512 KB 算法，勾选 Reset and Run。
3. 命令行编译：`UV4.exe -b SmartEnvWeb.uvprojx -j0 -o build.log`（本机 UV4 位于 `D:\qianrushi\Keil\UV4`）。
4. 下载后**退出调试**再按复位观察：调试器长时间暂停会把 PC13 拉低导致 DHT11 锁死（实验六已记录该现象）。

## 6. 烧录后先做这三步

| 步骤 | 操作 | 预期 |
|---|---|---|
| 1 | 串口助手 115200 8N1，观察 3 秒 | 每 2.1 s 一行 `ENV,...`（T2） |
| 2 | `python tools/pc_set_time.py --port COM5` | `0xFF 探测 -> ACK,n`，`校时应答 -> TIME,OK`（T5） |
| 3 | `python tools/pc_set_time.py --port COM5 --invalid` | `校时应答 -> TIME,INVALID`，LCD 时间不跳变（T6） |

## 7. 功能边界

- 无 RTC：复位回到初始日期时间，日期不自动跨日，断电不保持。
- 下行 7 字节无帧头/校验，靠 0xFF 重同步；发送中途被打断需重新探测。
- 星期只做 1–7 范围检查，不校验与日期是否匹配（与实验六一致）。
