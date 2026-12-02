# xcc-embed-202402-2411020074

**202402-2411020074-敬元欣**

嵌入式系统课程实验仓库。每个实验一个独立子目录，含 CubeMX 配置（`.ioc`）、Core 源码、HAL 库与 Keil MDK 工程文件；编译产物（`.o` `.axf` `.hex` `.map` `.crf` `.dep` 等）由 `.gitignore` 过滤，不纳入版本管理。

## 实验清单

| 目录 | 实验 | 主要内容 |
|---|---|---|
| `0501LEDWater` | 实验1 LED流水灯 | PF0~PF7 推挽输出，单灯移动（L1→L8→L1），低电平点亮 |
| `0602 MatrixKey` | 实验2 矩阵键盘寄存器扫描与键值显示 | PE4~PE6 逐行拉低、PE0~PE3 上拉读列，10 ms 消抖，键值以二进制显示在 8 颗 LED |
| `08-10_02_PWM_BreathingLED` | 实验3 PWM调光与按键控制呼吸灯 | TIM10_CH1 输出 10 kHz PWM（PSC=20、ARR=799），常亮/闪烁/呼吸三模式，K1(PE0) EXTI 切换，呼吸 2 s 与 4 s 两版 |
| `1103_UART_Mobile_Web` | 实验4 串口上报与手机网页监测 | USART1 文本上报 ENV/ERR/ACK/TIME，7 字节下行校时与 0xFF 重同步；`pc/` 为 Python 网关与手机网页 |

## 目录说明

```
xcc-embed-202402-2411020074/
├─ 0501LEDWater/                 实验1（CubeMX + Keil）
├─ 0602 MatrixKey/               实验2
├─ 08-10_02_PWM_BreathingLED/    实验3
│  ├─ 08-10_02_PWM_BreathingLED.ioc
│  ├─ Core/{Inc,Src}
│  ├─ Drivers/                   STM32F4 HAL + CMSIS
│  └─ MDK-ARM/                   Keil 工程（.uvprojx / .uvoptx / startup）
├─ 1103_UART_Mobile_Web/         实验4
│  ├─ SmartEnvWeb/               固件（同结构：.ioc / Core / Drivers / MDK-ARM）
│  ├─ pc/                        上位机：pc_gateway.py、web/index.html、启动脚本
│  └─ README.md                  协议与实现说明
└─ .gitignore
```

## 开发环境

- 主控：星火 STM32F407ZET6 开发板（板载 CMSIS-DAP，SWD 下载）
- 工具：STM32CubeMX 6.13.0、Keil MDK-ARM 5.38（ARM Compiler 6）、STM32CubeF4 HAL 1.27.1
- 上位机：Windows 11 + Python 3.11 + pyserial

## 说明

- 各工程克隆后可直接用 Keil 打开 `.uvprojx` 编译，源文件引用均齐全。
- 实验4 的构建产物、演示截图与实验报告按课程要求单独提交，不在本仓库内。
