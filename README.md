# 智能门锁与家庭终端（STM32F407 + FreeRTOS V11.3.1 + LVGL 8.3.11）

在 `total-stm32`（已移植 LVGL 8.3.11、FSMC TTL-LCD 320×240、触摸、TIM6 时基）基础上整合，并由原裸机协作式主循环移植到 **FreeRTOS V11.3.1 抢占式调度**（1 ms tick，Cortex-M4F RVDS/ARM_CM4F 移植，heap_4 20 KB）：
多通道开锁（薄膜键盘密码 / S50 卡 / 指纹 / 屏幕按钮）+ 双屏状态显示（OLED 门状态牌 + LVGL 主控屏）+ 串口调试终端。功能、引脚、启动日志与裸机版本完全一致。

- MCU：STM32F407ZET6（Keil 工程器件已改为 `STM32F407ZE`，IROM 512 KB，主频 168 MHz）
- RTOS：FreeRTOS Kernel V11.3.1（`FreeRTOS/`，取自已验证参考工程 `1214-queue-oled\freeRTOS`），6 个应用任务 + idle，优先级 1..6（见 §4）
- 工具链：Keil MDK5 / ARMCC V5.06 update 7（C99），工程文件 `USER/TOUCH.uvprojx`
- 源码编码：原有文件保持 GBK；本次新增驱动/应用代码为纯 ASCII（英文注释，GBK 兼容）；中文字符串与点阵字库由 `tools/gen_assets.py` 生成（UTF-8 转义字节，纯 ASCII 源码）
- 固件版本：`FW_VERSION_STR = "1.0.0"`（`BSP/board_config.h`）

## 1. 功能一览

| 入口 | 行为 |
|---|---|
| 4×4 薄膜键盘 | 0-9 输入，`*` 清空，`#` 立即校验，满 6 位自动校验；默认密码 `123456`；连错 3 次锁定 30 s |
| S50 卡（MFRC522） | 读 UID 比对白名单（AT24C02 最多 8 张）。**授权卡**：蜂鸣器响一声（60 ms）+ 开门；**未授权卡**：蜂鸣器急促三连响（50 ms 响 / 50 ms 断 ×3）+ OLED 大字显示「识别错误」2 s 后恢复门状态 + 终端提示未授权；**学卡模式**：读卡响一声并提示录入结果。空闲时每 120 ms 做一次**快速轮询**（只发单次 REQA，帧超时缩到约 8 ms，无重试/无重新初始化，无卡时不阻塞其他任务）；读到的卡立即 `Halt` 休眠，拿开前不再应答，因此同一张卡只会触发一次 |
| 指纹（ZW101） | 1:N 搜索匹配；匹配成功→开门；**陌生指纹（未收录的手指，或图像无法生成特征）**：OLED 第 2~4 页大字显示「识别错误」约 2 s 后自动恢复门状态，提示行 `FP FAIL`（1.8 s），终端打印 `[指纹] 指纹不匹配，验证未通过`，不触发开门、舵机不动、无蜂鸣器；采图/搜索为**非阻塞状态机**（auth 任务每 5 ms 推进一步），不卡 LVGL 与触摸；USART2 总线由互斥锁保护，终端做阻塞查询（菜单 9/10，最长约 1.2 s）期间识别步进自动让路（try-lock → `ZW_BUSY`） |
| TTL-LCD 触摸按钮 | 方案 C 界面底部「一键开门」/「立即关门」，与其它入口完全等价（统一事件队列） |
| 串口终端（USART1 115200） | **中文编号菜单 + 回显**（GBK 编码）：状态查询、开/关门、刷 S50 卡录入/删除/清空白名单、指纹录入/查询/清空、改密码、RTC 校时等，见 §5 |

门状态机（唯一真源 `APP/door_fsm.c`）：

```
已关门 LOCKED --(任一入口 EVT_UNLOCK_REQ)--> 已开门 OPEN   SG90 转到 CCR=20 (135°)，OLED/LCD 切"已开门"
已开门 OPEN   --(保持 5 s 自动 / EVT_LOCK_REQ)--> 已关门 LOCKED  SG90 回 CCR=5 (0°)
已开门期间再次收到开锁请求：只重置 5 s 保持计时
```

显示：
- **OLED（128×64）**：`SMART LOCK v1.0` 标题固定；第 2~4 页居中显示 24 px 汉字大字——平时为「已关门 / 已开门」，刷到未授权卡**或识别到陌生指纹**时临时显示「识别错误」2 s（`OLED_ALERT_MS`）后自动恢复门状态（换字前整块清除，无残影）；第 6~7 页显示 16 px ASCII 提示（`READY`、`PW: ****`、`PWD OK/ERR`、`CARD OK/DENY/ADDED/DUP/FULL`、`FP OK/FAIL/ENROLL/ADDED/ERROR`、`LOCKED 25s`）。提示串由 auth 任务写、oled 任务读（临界区保护），只在内容变化时改写对应页，不闪屏。
- **TTL-LCD（LVGL，方案 C「家庭中控分栏」）**：左侧深色状态栏（标题 / 门形状态图标 / 24 px 门状态 / 底部「欢迎回家」）；右侧（1）环境标题 + LSI RTC 时:分（2）温度 `24.5°C` + 进度条（3）湿度 `56%RH` + 进度条（4）上次开锁来源（5）底部「一键开门 / 立即关门」按钮。**「欢迎回家」**（16 px、亮绿 0x4ADE80、与门状态同帧驱动）：开门瞬间在侧栏底部 y=204 线性淡入（300 ms），整个开门期间保持显示，关门 / 立即关门 / 5 s 自动回锁时线性淡出（300 ms）后隐藏；淡入淡出由 UI 任务按 `bsp_tick_ms()` 步进文字透明度 0→255 实现（不依赖 `lv_anim`/`lv_timer`）。全部为**变化驱动刷新**（文字/数值未变不调用 `lv_label_set_text`），无 `lv_anim`、无定时器、约 18 个对象，保证流畅；LVGL 的所有调用（`lv_init`/`lv_timer_handler`/控件/触摸读取）只在 ui 任务内发生。

## 2. 引脚表（全部取自已验证参考工程，未做猜测）

| 模块 | 引脚 / 外设 | 参数 | 参考工程 |
|---|---|---|---|
| SG90 锁芯 | **PA6 → TIM3_CH1** (AF TIM3) | 50 Hz，PSC 8400-1，ARR 200-1，PWM2+低极性；CCR 5=0°（关） / 20=135°（开） | `1216-SG90-PWM` |
| ZW101 指纹 | **USART2：PA2 TX / PA3 RX** | 57600 8N1，RXNE 中断，帧结束用 3 ms 软件间隙判定（不占用 TIM3） | `1216-ZWT11` |
| MFRC522（S50） | **SPI3：PB3 SCK / PB4 MISO / PB5 MOSI**，PG7 CS，PG8 RST | 模式 0，8 bit，64 分频；初始化把 **PB14 拉高**以释放共用 SPI3 的板载 W25Q128 | `1204-oled_RFID` |
| OLED 128×64 | **PC11 SCLK / PC8 SDIN / PC6 RST / PD7 DC / PD6 CS** | 软件 4 线 SPI，SSD1306 | `1204-oled_RFID` |
| 4×4 薄膜键盘 | 行：**PC9 / PB6 / PE6 / PA8**；列：**PC7 / PG15 / PA4 / PB7** | 列上拉输入、行推挽输出；5 ms 节拍 + 15 ms 消抖，非阻塞 | `1216-GPIO-keyboard` |
| DHT11 温湿度 | **PG9** 单总线 | 每 3 s 采样（失败 1 s 后重试）；18 ms 启动低电平用 `delay_ms` → `vTaskDelay` 让出 CPU，随后约 4~5 ms 位采样在最高优先级 env 任务（prio 6）内完成、不被其他任务抢占 | `1124-DHT11` |
| 蜂鸣器 | **PF8** 推挽输出，高电平响（板载有源蜂鸣器） | 授权卡/学卡读卡响一声 60 ms；未授权卡急促三连响（50 ms 通 / 50 ms 断 ×3，共约 250 ms）；上电初始化拉低 | `1204-oled_RFID/beep.c` |
| TTL-LCD + 触摸 | FSMC：PD0/1/4/5/8/9/10/14/15、PE7~15、PF12、PG12、PB15 背光；触摸 PB0/PB1/PB2/PF11/PC13 | 320×240 RGB565（沿用原移植的逻辑分辨率设置） | `total-stm32` |
| AT24C02 | **PB8 SCL / PB9 SDA** | 软件 I2C；本工程配置区基址 **96**（避开触摸校准 40~53 与 24cxx 检测字节 255） | `total-stm32` |
| 调试终端 | **USART1：PA9 TX / PA10 RX** | 115200 8N1，`printf` 经 `APP/app_log` 递归互斥锁串行化后重定向（`usart1_putc` 轮询 TXE） | `total-stm32` |
| LED / 板载键 | LED0=PF9（开锁亮，由 ctrl 任务跟踪门状态），LED1=PF10（500 ms 心跳，由 ctrl 任务用 `bsp_tick_elapsed` 翻转）；板载键 PE2~PE4/PA0 未使用 | — | `total-stm32` |

定时器 / 中断占用（无冲突）：

| 资源 | 用途 | 定义位置 |
|---|---|---|
| TIM3 (PWM, 无中断) | SG90 | `HARDWARE/SERVO/servo.c` |
| TIM6 (1 ms 中断, 抢占优先级 1) | LVGL tick（`lv_tick_inc(1)`） | `LVGL/lv_port_tick.c`（原样保留） |
| TIM7 (1 ms 中断, 抢占优先级 2 / 子 2) | 应用时基 `bsp_tick_ms()` | `BSP/bsp_tick.c` |
| USART1 IRQ (抢占优先级 2 / 子 2) | 终端 RX 环形缓冲 | `SYSTEM/usart/usart.c` |
| USART2 IRQ (抢占优先级 2 / 子 0) | ZW101 RX | `HARDWARE/ZW101/zw101.c` |
| SysTick (异常优先级 15) | FreeRTOS 1 ms 系统节拍（`port.c` 提供 `SysTick_Handler`） | `FreeRTOS/port.c` + `FreeRTOS/include/FreeRTOSConfig.h` |
| PendSV / SVC (异常优先级 15 / 最低) | FreeRTOS 任务切换 / 第一个任务启动（`port.c` 的 `PendSV_Handler`/`SVC_Handler`；`USER/stm32f4xx_it.c` 中原空函数已删除） | `FreeRTOS/port.c` |
| NVIC 优先级分组 | `NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4)`（4 位全抢占，与 `configPRIO_BITS 4`、`configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5` 匹配）；所有外设中断抢占优先级 1~2（≤4），**任何 ISR 都不调用 FreeRTOS API** | `USER/main.c` |
| IWDG | 标称 4 s 独立看门狗（LSI/64，重装 2000，实际 2.7~7.5 s），仅 ctrl 任务在 5 个工作线程 2.0 s 健康窗口全部满足时喂狗；调试停止时冻结 | `BSP/bsp_wdg.c` + `USER/main.c:wdg_health_check()` |

## 3. 目录结构（新增/改动部分）

```
total-stm32/
├─ BSP/
│   ├─ board_config.h        引脚/参数/默认密码集中配置
│   ├─ bsp_tick.c/.h         TIM7 1 ms 时基
│   ├─ bsp_wdg.c/.h          IWDG 4 s
│   └─ bsp_rtc.c/.h          LSI RTC（掉电不保存，可用终端校时）
├─ HARDWARE/
│   ├─ SERVO/servo.c/.h      PA6 TIM3_CH1 SG90
│   ├─ KEYPAD/keypad.c/.h    4x4 薄膜键盘（非阻塞消抖）
│   ├─ MFRC522/mfrc522.c/.h  SPI3 读卡（移植自 1204-oled_RFID）
│   ├─ OLED/oled.c/.h, oledfont.h, oled_cn.c/.h
│   ├─ DHT11/dht11.c/.h      PG9（移植自 1124-DHT11）
│   ├─ BEEP/beep.c/.h        PF8 有源蜂鸣器（刷卡成功响一声）
│   └─ ZW101/zw101.c/.h      USART2 非阻塞指纹状态机（识别 + 录入）
├─ APP/
│   ├─ app_log.c/.h          printf/putchar 线程安全重定向（递归互斥锁 + vprintf）
│   ├─ app_events.c/.h       轻量事件队列（EVT_UNLOCK_REQ / EVT_LOCK_REQ，临界区保护）
│   ├─ app_store.c/.h        AT24C02 密码 + 卡白名单（魔数 + 校验和，失败回退默认；递归互斥锁）
│   ├─ door_fsm.c/.h         门状态机（5 s 自动回锁，仅 ctrl 任务驱动）
│   ├─ app_auth.c/.h         密码/刷卡/指纹 → 事件 + OLED 提示行（auth 任务）
│   ├─ app_env.c/.h          DHT11 采样（env 任务，临界区发布缓存）
│   ├─ app_oled.c/.h         OLED 门状态牌（oled 任务）
│   ├─ app_terminal.c/.h     USART1 中文编号菜单终端（term 任务）
│   ├─ ui_lvgl.c/.h          LVGL 方案 C 界面（仅 ui 任务调用 LVGL）
│   ├─ ui_font_cn.c/.h       生成的 16/24 px 中文子集（LVGL 回调字体）
│   └─ ui_strings.h          生成的 UTF-8 界面字符串
├─ FreeRTOS/                 FreeRTOS Kernel V11.3.1（取自 1214-queue-oled\freeRTOS）
│   ├─ tasks.c list.c queue.c heap_4.c port.c    ← 仅这 5 个在 Keil 工程内（RVDS/ARM_CM4F 移植）
│   ├─ event_groups.c timers.c stream_buffer.c   ← 随参考工程复制，**不参与编译**（configUSE_TIMERS 0）
│   └─ include/              FreeRTOS 头文件 + 本工程 FreeRTOSConfig.h（168 MHz / 1000 Hz tick /
│                            MAX_PRIORITIES 7 / heap 20 KB / MINIMAL_STACK 128 字 / 递归互斥锁 /
│                            栈溢出检查 2 / malloc 失败钩子 / PRIO_BITS 4 / 向量名映射 / configASSERT）
├─ tools/
│   ├─ gen_assets.py         生成 UI 字库 / 字符串 / OLED 字库 / 中文终端文案（PC 端运行，需 PIL + simhei.ttf）
│   ├─ update_keil.py        幂等更新 uvprojx（加分组/文件/包含路径/器件；FreeRTOS 组 5 个文件、APP 组加 app_log.c、IncludePath 加 ..\FreeRTOS\include）与 lv_conf.h 字体开关
│   └─ glyph_preview.png     字库预览
├─ SYSTEM/delay/delay.c/.h   重写：delay_us = DWT->CYCCNT 忙等；delay_ms = 调度器未启动忙等 / 已启动 vTaskDelay（不再碰 SysTick 寄存器）
├─ SYSTEM/usart/usart.c/.h   USART1 RX 环形缓冲 + usart1_putc() 轮询发送 + fputc 重定向
├─ USER/main.c               重写：初始化顺序（与原裸机版一致、打印不变）→ 6 个任务 + 看门狗健康监视 + FreeRTOS 钩子
├─ USER/stm32f4xx_it.c       删除原空 SVC_Handler/PendSV_Handler/SysTick_Handler（改由 port.c 提供）
├─ CORE/startup_stm32f40_41xxx.s  Stack_Size 0x400 → 0x800（2 KB 主栈）
└─ USER/TOUCH.uvprojx        新增 BSP / MODULES / APP / FreeRTOS 分组，IncludePath 加 ..\FreeRTOS\include，FWLIB 增 spi/rtc/pwr/iwdg/dbgmcu，LVGL_font 增 montserrat_16/24
```

## 4. FreeRTOS 任务划分与实时性

`USER/main.c` 先执行与裸机版本**完全相同**的上电初始化（`app_log_init()` → NVIC 分组 4 → USART1/打印 → TIM7 → LED/蜂鸣器/LCD/按键/触摸 → LVGL → RTC → EEPROM → 事件队列 → 舵机 → 键盘 → MFRC522 → DHT11 → ZW101 握手 → auth/OLED/UI/终端初始化 → `bsp_wdg_init()`），打印顺序与原版一致；随后 `xTaskCreate()` 创建 6 个任务并 `vTaskStartScheduler()`，由 FreeRTOS V11.3.1 抢占式调度接管。**不再有裸机主循环 `while(1)`**（只剩启动失败/断言/钩子的兜底死循环）。

### 4.1 任务表（与 `USER/main.c` 头部注释一致）

| 任务 | 优先级 | 栈（字/字节） | 周期 | 职责 / 独占资源 |
|---|---|---|---|---|
| `env` | 6（最高） | 384 / 1536 | 20 ms 轮询；DHT11 每 3 s（失败 1 s 重试） | PG9 DHT11 单总线：18 ms 启动低电平经 `delay_ms`→`vTaskDelay` 让出 CPU，随后约 4~5 ms 位采样在最高优先级完成、不被其他任务打断；经临界区发布温湿度缓存 |
| `ui` | 5 | 1024 / 4096 | 10 ms | **唯一**调用 LVGL 的任务：`lv_timer_handler()`（渲染 + `TP_Scan` 触摸输入）+ `ui_lvgl_task()`（方案 C 控件 + 「欢迎回家」300 ms 淡入淡出）；按钮回调只 `app_event_post()` |
| `auth` | 4 | 512 / 2048 | 5 ms | 键盘扫描/消抖、MFRC522 每 120 ms 快速轮询、ZW101 识别/录入状态机（try-lock）、蜂鸣器、OLED 提示 `set_hint` |
| `term` | 3 | 512 / 2048 | 10 ms | USART1 中文编号菜单终端；菜单 9/10 的 ZW101 阻塞查询最长约 1.2 s，只阻塞本任务 |
| `oled` | 2 | 384 / 1536 | 20 ms | SSD1306 软件 SPI 刷新（变化才写）；经 `app_auth_get_oled_hint()` 取提示串 |
| `ctrl` | 1（最低） | 384 / 1536 | 10 ms | `door_task()` 5 s 自动回锁 → 事件队列排空 → `door_handle_event()`；LED0 门状态；LED1 500 ms 心跳；**IWDG 健康监视与喂狗** |
| idle | 0 | 128 / 512 | — | FreeRTOS 空闲任务（`configMINIMAL_STACK_SIZE 128` 字） |

优先级依据：ui 必须高于 auth/term/oled/ctrl，保证触摸与界面始终可被抢占式刷新；env 最高是因为 DHT11 位采样要求 µs 级连续；所有跨任务数据都经 4.2 的同步对象发布。

### 4.2 同步对象

| 对象 | 位置 | 类型 | 保护内容 / 规则 |
|---|---|---|---|
| 日志锁 `s_log_mtx` | `APP/app_log.c` | 递归互斥锁 | `app_log.h` 在包含它的应用源文件里 `#undef printf/putchar` 后重定向到 `app_log_printf()`/`app_log_putchar()`：整行在锁内 `vprintf`（底层 `fputc`→`usart1_putc` 轮询 TXE），不同任务的行不会交错；`app_log_init()` 最先调用创建锁；调度器未启动时单线程直接输出不取锁 |
| 事件队列 | `APP/app_events.c` | `taskENTER_CRITICAL`/`taskEXIT_CRITICAL`（仅升 BASEPRI，屏蔽优先级 ≥5 的中断，临界区几 µs） | 深度 8 的环形队列；投递方：auth 任务、term 任务、ui 任务内的 LVGL 按钮回调（均在任务上下文，**无 ISR 投递**）；消费方：仅 ctrl 任务 |
| 存储锁 `s_store_mtx` | `APP/app_store.c` | 递归互斥锁（`app_store_init()` 创建） | `app_store_set_pwd/card_add/card_del/card_clear` 全程持锁，含 `store_save()` 的 6 页 × `delay_ms(6)`（已改为让出 CPU，优先级继承生效，term prio 3 持锁时被提升到 4 但仍低于 ui 5）；只读 getter 不加锁 |
| 指纹总线锁 `s_zw_mtx` | `HARDWARE/ZW101/zw101.c` | 普通互斥锁（`zw101_init()` 创建） | 保护 USART2 命令/响应与识别/录入两个状态机：`zw101_identify_step()/zw101_enroll_step()` 用 `xSemaphoreTake(mtx, 0)` **try-lock**，拿不到返回 `ZW_BUSY`（auth 任务因此永不等待）；`zw101_handshake/delete_all/get_count/enroll_begin/enroll_cancel` 用 `portMAX_DELAY` 阻塞取锁（调度器启动前不加锁）；`enroll_stage/last_page_id/last_score` 只读不加锁；持锁期间不打印日志 |
| 提示串 `s_hint` | `APP/app_auth.c` | 临界区 | `set_hint()` 写、`app_auth_get_oled_hint()` 读，整串拷贝在临界区内完成 |
| 温湿度缓存 | `APP/app_env.c` | 临界区 | env 任务发布、`app_env_get()` 读取（返回 bit0 温度有效 / bit1 湿度有效） |

加锁顺序：不存在嵌套取锁（`zw` 锁内不取日志锁，`store` 锁内不取其他锁，`app_log` 锁内不调用业务函数），无死锁/优先级反转路径。

### 4.3 时基与延时

- **SysTick（异常优先级 15，最低）**：FreeRTOS 1 ms 节拍（`configCPU_CLOCK_HZ 168 MHz`、`configTICK_RATE_HZ 1000`）；`SysTick_Handler`/`PendSV_Handler`/`SVC_Handler` 由 `FreeRTOS/port.c` 提供（`FreeRTOSConfig.h` 做向量名映射，`USER/stm32f4xx_it.c` 原空函数已删除，map 中三者均来自 `port.o`）。
- **TIM7（抢占优先级 2）**：`bsp_tick_ms()` 应用时基——所有业务周期（120 ms 刷卡轮询、5 ms 键盘、每 3 s DHT11、OLED 20 ms、终端轮询、LED1 500 ms、看门狗心跳窗口）。
- **TIM6（抢占优先级 1）**：ISR 内 `lv_tick_inc(1)`（LVGL 规定的 ISR 用法，单次对齐写，线程安全）；`lv_timer_handler()` 在 ui 任务内每 10 ms 调用。
- **USART1 / USART2 RXNE（抢占优先级 2）**：只做环形缓冲入队/记时间戳，不调用任何 FreeRTOS API，也不 `printf`/`delay`。
- **`delay_us(n)`**：`DWT->CYCCNT` 忙等（168 周期/µs）；首次调用惰性置 `CoreDebug->DEMCR.TRCENA`、清 `CYCCNT`、置 `DWT->CTRL.CYCCNTENA`（无需调试器连接；`n×168` 仅在 n > 25 s 时溢出 32 位）。启动阶段（LCD/OLED `delay_ms`）已先完成初始化，无并发初始化竞争。
- **`delay_ms(n)`**：`xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED` → `vTaskDelay(pdMS_TO_TICKS(n))`（1 tick = 1 ms，让出 CPU）；调度器未启动（上电初始化）→ `delay_us(1000)` 循环忙等。因此运行时的 `beep_once/beep_triple`、EEPROM 6 ms 页写、`MFRC522_PollCard` 失败路径 `delay_ms(1/2)`、DHT11 18 ms 启动低电平、ZW101 阻塞轮询 `delay_ms(1)` 都会让出 CPU（裸机时此处为纯忙等）。
- **NVIC 优先级分组**：`NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4)`（4 位全抢占 0..15，与 `configPRIO_BITS 4`、`configLIBRARY_LOWEST_INTERRUPT_PRIORITY 15`、`configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5` 一致）；所有外设中断抢占优先级 1~2（≤4），高于 `configMAX_SYSCALL_INTERRUPT_PRIORITY` 的“不允许调 API”界限，故任何 ISR 都不能/也没有调用 FreeRTOS API。

### 4.4 看门狗健康监视

- IWDG：`LSI/64`，重装 2000 → 标称约 4 s（LSI 17~47 kHz 对应约 7.5~2.7 s）；`DBGMCU_IWDG_STOP` 调试暂停时冻结；在创建任务之前由 `bsp_wdg_init()` 启动（之前约 2~3 s 的启动阶段不喂狗也不受狗约束）。
- 5 个工作线程（ui/auth/term/oled/env）每轮循环各 `hb_xxx++`（`volatile uint16_t`，16 位回绕周期 ≥ 327 s）。`task_ctrl` 每 10 ms 在 `wdg_health_check(now)` 中采样：某计数距上次变化超过 **2000 ms** 即判卡死，当轮不喂狗；全部 5 个新鲜才 `bsp_wdg_feed()`。首次调用以当前计数为基线（priming）。
- 结果：任一工作线程卡死 → 最迟 2.0 s 后停止喂狗 → IWDG 在其后 2.7~7.5 s 内复位；`task_ctrl` 自身卡死则无人喂狗同样复位。
- 2.0 s 窗口覆盖最长合法静默：终端单条 ZW101 阻塞查询 ≤ 约 1.21 s（`ZW101_TERM_TIMEOUT_MS 1200` + ~10 ms 发送/打印）；`terminal_task` 每次调用只处理一行命令（处理完即 `return`，剩余字节下次 10 ms 后继续），连续粘贴的多条查询不会叠加阻塞；窗口与快 LSI 下 IWDG 最小 2.72 s 之间约 720 ms 余量。
- `xTaskCreate` 失败（堆耗尽）→ `task_create_failed()` 打印 `[BOOT] task create failed: xxx` 后停在兜底循环，由 IWDG 约 4 s 后复位。

### 4.5 FreeRTOS 堆与钩子

- `configTOTAL_HEAP_SIZE = 20 × 1024 = 20,480 B`（`heap_4.c` 的 `ucHeap`，静态 ZI，map 中 `ucHeap ... Data 20480 heap_4.o(.bss)`）；未使用 `configAPPLICATION_ALLOCATED_HEAP`。估算占用：6 个任务栈 3,072 字 = 12,288 B + idle 栈 512 B + 7 个 TCB（`configMAX_TASK_NAME_LEN 16`，V11 TCB ≈ 140 B）≈ 1.0 KB + 3 个互斥锁（队列结构 ≈ 104 B + heap_4 块头）≈ 0.35 KB + 块对齐/尾块开销 ≈ 0.2 KB ≈ **14.3 KB**，剩余约 6 KB（≈30%）。运行期不再动态申请 FreeRTOS 堆（队列/信号量仅启动时创建）。
- `configCHECK_FOR_STACK_OVERFLOW 2` → `vApplicationStackOverflowHook(TaskHandle_t, char*)`（`USER/main.c`）：关中断死循环（不打印，避免日志锁本身是受害者），IWDG 随后复位；调试时可看 `pcTaskName` 定位。
- `configUSE_MALLOC_FAILED_HOOK 1` → `vApplicationMallocFailedHook()`（`main.c`）：同上。
- `configUSE_TIMERS 0`（`tasks.c`/`queue.c` 内相关代码不编译）、`configUSE_TRACE_FACILITY 0`、`configUSE_TIME_SLICING 1`、`configUSE_MUTEXES/RECURSIVE_MUTEXES/COUNTING_SEMAPHORES 1`、`INCLUDE_vTaskDelay/vTaskDelete/xTaskGetSchedulerState/xTaskGetCurrentTaskHandle/uxTaskGetStackHighWaterMark 1`；`timers.c`/`event_groups.c`/`stream_buffer.c` 仅随参考工程复制到 `FreeRTOS\`，**不在 Keil 工程内**（map 无 `timers.o/event_groups.o/stream_buffer.o`）。
- `configASSERT(x)`：关中断死循环（同样由 IWDG 收尾）。

### 4.6 实时性要点（谁能挡住 UI）

- **env（6）> ui（5）**：DHT11 位采样约 4~5 ms（每 3 s 一次；传感器缺失时每 1 s 一次约 4.6 ms 超时返回）+ 首次成功/由有效转失败时的一行中文提示（约 80 B ≈ 7 ms @115200），是 UI 的主要抖动来源（约 5~12 ms、低频）；18 ms 启动低电平期间 `delay_ms` 让出 CPU，不占 CPU。
- **auth（4）< ui（5）**：刷卡快速轮询约 8 ms（`MFRC522_ToCard` 忙等，可被 ui/env 抢占）；授权卡/学卡单声 60 ms、未授权三连响 250 ms、EEPROM 整存（6 页 × 6 ms + 位操作 ≈ 40 ms）期间 `delay_ms` 让出 CPU，不会饿死 ui。
- **term（3）**：指纹阻塞查询（≤1.2 s）只让 term 任务自己 `vTaskDelay(1)` 等待，期间 ui/env/auth/oled 全速运行；auth 的指纹步进 try-lock 拿到 `ZW_BUSY` 自动跳过，键盘/刷卡照常 —— 这是相对裸机版本最大的体验改进（裸机时整个主循环停在终端命令里）。
- **oled（2）** 软件 SPI 刷新只在内容变化时发生，可被更高任务随时抢占；**ctrl（1）** 最低，但所有更高任务都 `vTaskDelay`，ctrl 每 10 ms 必然运行一次。
- 端到端时延：LCD 按钮点击（ui 任务内投递事件）→ ctrl 下一轮（≤10 ms）处理 → 舵机/门状态变化 → ui 下一轮（≤10 ms）刷新界面，约 20 ms 内可见；键盘密码 → auth 5 ms 周期 → 事件 → ctrl ≤10 ms。
- 终端菜单整页输出约 600 B（≈55 ms，持日志锁期间可被 ui 抢占）只会让同样要打印的 auth/term 短暂等待日志锁，不影响 UI 与触摸。
- LVGL：只有 ui 任务调用 `lv_*`（启动阶段的 `lv_init`/`lv_port_*_init`/`ui_lvgl_init` 由 main 在调度器启动前单线程完成）；`lv_tick_inc(1)` 由 TIM6 ISR 提供；`ui_lvgl_task(now)` 的 `now` 取自本轮 `lv_timer_handler()` 之前的 `bsp_tick_ms()`，「欢迎回家」淡入淡出最多滞后一帧（≤ 一次渲染时间），不影响观感。

## 5. 串口终端（USART1，115200 8N1，中文菜单 + 回显）

串口助手显示编码请设为 **GBK/ANSI**：终端输出全部为 GBK 中文（启动日志、门锁/认证/环境提示、菜单均为中文）。
上电后自动打印中文横幅 + 功能菜单，在 `门锁终端> ` 后输入菜单编号（0~17）回车即可，全程只需输入数字（时间加冒号）：

| 编号 | 功能 | 说明 |
|---|---|---|
| 1 | 查看门锁状态 | 门状态 / 上次开锁来源 / 回锁倒计时 / 运行秒数 / 白名单数量 / 指纹状态 / 温湿度 / 时间 |
| 2 | 开门 | 来源记为「串口终端」 |
| 3 | 关门 | 立即回锁，并打印本次保持时长 |
| 4 | 查看卡片白名单 | 列出行号与卡号 |
| 5 | 录入新卡 | 进入学卡模式：15 s 内刷一张 S50 卡即加入白名单并掉电保存（输入 16 可取消） |
| 6 | 删除白名单卡片 | 按提示输入要删除的序号（从 1 开始，输入 0 取消） |
| 7 | 清空全部卡片 | 立即清空白名单 |
| 8 | 录入指纹 | ZW101 录入流程：按提示平稳按 5 次手指，自动分配模板号 |
| 9 | 查询指纹模板数量 | 阻塞约 1.2 s 上限（仅 term 任务等待，UI/触摸/键盘/刷卡不受影响）；指纹录入进行中会被拒绝 |
| 10 | 清空全部指纹 | 需再输入一次 10 确认，输入其他内容取消（确认后阻塞约 1.2 s 上限，仅 term 任务等待） |
| 11 | 修改开门密码 | 按提示输入 6 位数字（输入 0 取消），保存到 AT24C02 |
| 12 | 查看当前时间 | LSI RTC 时:分:秒 |
| 13 | 设置时间 | 按提示输入 时:分:秒（如 09:30:00，输入 0 取消） |
| 14 | 查看室内温湿度 | 最近一次 DHT11 读数，传感器无效时显示 `--（传感器无效）` |
| 15 | 查看固件版本 | — |
| 16 | 取消学卡 / 取消指纹录入 | 无进行中任务时给出提示 |
| 17 | 重启设备 | 软件复位 |
| 0 | 重新显示菜单 | — |

兼容入口：仍保留 `help/menu/status/open/close/lock/env/time/version/reset/cancel` 这些简单 ASCII 单词（反馈同样是中文），其余旧命令已由编号菜单取代。

## 6. 编译与烧录

- 打开 `USER/TOUCH.uvprojx`（Keil MDK5，器件 STM32F407ZE，ARMCC V5.06），或命令行：
  `D:\MDK-543a\UV4\UV4.exe -r USER\TOUCH.uvprojx -j0 -o build.log`（`-r` 全量重建；`-b` 增量）
- 构建配置：C99、Optimization `-O1`（沿用工程原设置）；`tools/update_keil.py` 可幂等重建工程的分组/文件/包含路径（FreeRTOS 组 5 个文件：tasks.c/list.c/queue.c/heap_4.c/port.c；APP 组含 app_log.c；`IncludePath` 含 `..\FreeRTOS\include`；**不包含** timers.c/event_groups.c/stream_buffer.c）。
- 输出：`OBJ\TOUCH.axf` / `TOUCH.hex` / `TOUCH.map`，SWD 下载（PA13/PA14，保留）。
- UV4 命令行退出码：0 = 无错无告警，1 = 有告警无错误（本工程为 1，18 条 LVGL 原库告警），≥2 = 有错误。
- 命令行编译结果见文末「验证记录」。

## 7. 上电启动日志（终端，中文）

```
智能门锁 · 家庭终端  固件版本 1.0.0 启动中...
液晶屏识别码:9341
液晶屏分辨率:320 x 240
触摸屏输入设备已注册
图形界面库 LVGL 8.3.11 已就绪（屏幕 320x240，RGB565）
存储芯片 AT24C02 正常，已保存卡片 0 张
刷卡模块 MFRC522 自检通过（版本 0x92）
指纹模块 ZW101 握手成功，指纹开锁可用
OLED 门状态屏已就绪
液晶主界面（方案 C 家庭中控分栏）创建完成
（接着打印中文横幅、0~17 功能菜单与“门锁终端> ”提示符）
```

- FreeRTOS 版本的上电初始化顺序与打印内容与裸机版本**完全一致**（逐条相同）；以上日志打印完毕后 `xTaskCreate()` 创建 6 个任务并 `vTaskStartScheduler()`，之后不再有 init 日志，直接进入运行态（LED1 开始 500 ms 心跳，OK 界面由 ui 任务刷新）。
- 出现 `未检测到存储芯片 AT24C02...` → 查 PB8/PB9 与 AT24C02；此时密码/白名单使用 RAM 默认值（重启丢失）。
- 出现 `刷卡模块 MFRC522 自检异常（版本 0x00）...` → 查 SPI3（PB3/4/5）、CS PG7、RST PG8、模块供电。
- 出现 `指纹模块 ZW101 握手失败...` → 查 PA2/PA3 是否交叉、57600、模块供电；握手失败时指纹通道自动禁用，其余功能不受影响。
- 串口助手显示乱码 → 把显示编码改为 GBK/ANSI 并重新打开串口。

## 8. 待按实际硬件确认的项

- 密码默认 `123456`、开放时间 5 s、连错 3 次锁 30 s、开门角 135°：均在 `BSP/board_config.h` 修改。
- RTC 使用 LSI 内部时钟，无 VBAT 时每次冷启动从 00:00:00 开始，需在终端执行菜单 13 校时；分频按 32768 Hz 计算而 LSI 实际约 32 kHz，走时约偏快 2%（1 小时约快 1 分多钟），演示前校时即可。
- 菜单 5 学卡模式 15 s 内刷到的**任意**未入名单卡片都会被加入白名单，测试时注意读卡区周围不要放别的卡。
- DHT11 数据脚为开漏无上拉模式，需模块自带上拉电阻（与 1124-DHT11 参考一致）。
- 触摸屏坐标/校准沿用原工程（原 `TP_Init` 逻辑未改动）；若触摸按钮点击偏移，需重新校准。
- RTOS 版本需上板确认的项：
  1. **DWT 延时**：`delay_us()` 依赖 `CoreDebug->DEMCR.TRCENA` + `DWT->CYCCNT`，Cortex-M4 无需调试器连接即可工作；若上板发现 LCD/OLED 启动延时异常或 DHT11 读数全失败，优先示波器核对 `delay_us` 量级。
  2. **2.0 s 看门狗健康窗口**：正常操作不应复位（LED1 心跳持续、串口不出现新的启动横幅）。终端每次只处理一行命令，单条阻塞查询 ≤1.21 s < 2.0 s，连续粘贴也不会叠加阻塞；若仍出现意外重启，请记录复位前最后一条日志反馈。
  3. **栈水位**：`ctrl` 任务栈已加大到 384 字（1.5 KB，经 `door_fsm` 调用 `printf` 走 ARMCC 格式化）；`configCHECK_FOR_STACK_OVERFLOW 2` + `vApplicationStackOverflowHook()` 会在溢出时关中断停住并由 IWDG 复位（表现为约 4~7 s 后重启）。若调试器可用，建议在 `vTaskStartScheduler` 前设断点后检查各任务 `pxStack` 的 0xA5 填充水位（或临时调用 `uxTaskGetStackHighWaterMark()`，已开启 `INCLUDE_uxTaskGetStackHighWaterMark 1`）。
  4. **ZW101 帧内间隙（已修复）**：`zw_send()` 在字节循环与 TC 等待外使用 `vTaskSuspendAll()/xTaskResumeAll()`（仅调度器运行期间），一帧 12~17 字节（约 2~3 ms）连续发出，不再被 env/ui 任务抢占拉长；若上板仍偶发 `[指纹] 指纹验证超时`，请记录频率与终端输出反馈（见 `TEST_CHECKLIST.md` §12.5）。

## 9. 验证记录（2026-12-17）

**已做**
- Keil 命令行**全量重建**（`UV4.exe -r USER\TOUCH.uvprojx -j0 -o USER\build_audit.log`，ARMCC V5.06 update 7，2026-12-17 FreeRTOS 移植后独立复验）：**0 Error(s)，18 Warning(s)**（`"..\OBJ\TOUCH.axf" - 0 Error(s), 18 Warning(s).`），18 条告警全部来自 LVGL 原库（`..\LVGL\src\...`，共 12 个文件：lv_event/lv_obj_draw/lv_draw_sw_rect/lv_grid×2/lv_hal_disp/lv_theme_default/lv_style×3/lv_lru×2/lv_mem/lv_tlsf×3/lv_font_fmt_txt/lv_span），`BSP/HARDWARE/APP/SYSTEM/USER/FreeRTOS` 代码 **0 告警**；UV4 退出码 1 仅表示"有告警无错误"。日志 `USER/build_audit.log`（GBK）。
- 存储占用（`OBJ/TOUCH.map`，FreeRTOS 版本）：`Program Size: Code=242992 RO-data=79416 RW-data=1540 ZI-data=99572` → Flash 占用 323,948 B（**316.4 KB / 512 KB，61.8%**；map：Total RO 322,408 B + RW 1,540 B = ROM 322,864 B），RAM 占用 101,112 B（**98.7 KB / 128 KB，77.1%**；其中 FreeRTOS `ucHeap` 20,480 B、主栈 `Stack_Mem` 2,048 B（0x800）、C 库 `Heap_Mem` 512 B、LVGL 内存池 48 KB），CCM 64 KB 未使用。产物 `OBJ/TOUCH.axf`、`OBJ/TOUCH.hex` 已重新生成。
- 链接符号复核（`OBJ/TOUCH.map`）：`SysTick_Handler`（port.o .text）、`PendSV_Handler` / `SVC_Handler`（port.o .emb_text）、`vTaskStartScheduler`/`xTaskCreate`（tasks.o）、`vApplicationStackOverflowHook`/`vApplicationMallocFailedHook`（main.o，分别被 tasks.o / heap_4.o 引用）、`ucHeap`（heap_4.o .bss，20480 B）、`TIM6_DAC_IRQHandler`（lv_port_tick.o）、`TIM7_IRQHandler`（bsp_tick.o）、`USART1_IRQHandler`（usart.o）、`USART2_IRQHandler`（zw101.o）；**map 中无 `timers.o` / `event_groups.o` / `stream_buffer.o`**（未链接）。`USER/TOUCH.uvprojx`：FreeRTOS 组 5 个文件（tasks.c/list.c/queue.c/heap_4.c/port.c）、APP 组含 app_log.c、`IncludePath` 含 `..\FreeRTOS\include`；`tools/update_keil.py` 在副本上重跑两次结果字节一致（幂等）。
- 模块自检：DHT11 / OLED 驱动在主机 gcc `-fsyntax-only` 下校验通过；ZW101 驱动自带模拟模块跑通 23 个场景（握手/识别/录入/超时/溢出/取消等）；LVGL 方案 C 界面用真实 LVGL 源码做过无屏渲染预览（`tools/ui_preview/shot*.png`，为移除蓝牙行之前的版式参考），几何与点击事件符合设计。
- 独立整合测试智能体（与各模块开发智能体分离）做了引脚/中断/实时性/协议审计，并提出 4 项问题 + 1 项待确认，全部已处理：
  1. RFID 空闲轮询原会阻塞约 0.35 s/次 → 新增 `MFRC522_PollCard()`（仅单次 REQA、帧超时 ≈8 ms、无重试/无重新初始化），`rfid_task` 改为每 120 ms 快速轮询；
  2. 同一张卡留在读卡区会被 WUPA 唤醒重复触发 → 快速轮询只用 REQA，`Halt` 后卡片拿开前不再应答；
  3. OLED 提示行只清第 6 页导致第 7 页残影 → 第 6、7 页一起清；
  4. 指纹录入中执行 `fp info`/`fp delall` 会使录入状态卡死 → 终端拒绝并提示先 `cancel`，驱动被复位时 `app_auth` 自动退出录入；
  5. 界面字库 `adv_w` 单位错误（汉字只显示第一个字）→ 生成器改为像素值并重新生成字库（已由界面智能体在无屏渲染中发现并验证修复）。
- 2026-12-17 下午改进：USART1 终端输出全部中文化（启动日志、门锁/认证/环境/操作提示）+ 编号式中文功能菜单（0~17）；文案集中在 `APP/app_strings_gbk.h`（`tools/gen_assets.py` 生成，纯 ASCII 转义 GBK 字节，98 条已逐条回译校验）；输入只需数字，改密码/删卡/设时间/清空指纹均为中文交互式提问；同时把 LCD 驱动原有的两处英文启动打印改为中文、关闭 LVGL 英文日志输出（`LV_USE_LOG 0`）；最终全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 2026-12-17 傍晚改进：新增蜂鸣器驱动 `HARDWARE/BEEP`（PF8 有源蜂鸣器，高电平响），上电初始化拉低；读卡提示音规则见下一条"下午二次改进"（授权卡/学卡单声 60 ms，未授权卡三连响）。重新全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 2026-12-17 下午二次改进（RFID 未授权卡反馈）：`handle_card()` 分支化蜂鸣器与显示——授权卡响一声 60 ms 并开门；学卡模式读卡响一声；**未授权卡先急促三连响（`beep_triple(50,50)` 共约 250 ms），随后调用 `app_oled_show_alert(UI_STR_ERR_RECOG, …, 2000)` 在 OLED 第 2~4 页居中显示 24 px「识别错误」，2 s 后自动恢复「已关门/已开门」，同时第 6~7 页提示行显示 `CARD DENY`**。OLED 字库子集扩充 4 个汉字（识/别/错/误，共 8 个 24 px 字模），`tools/gen_assets.py` 生成并校验；重新全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 2026-12-17 晚②：LCD 方案 C 左栏底部新增「欢迎回家」：`gen_assets.py` 增 `UI_STR_WELCOME`（字库子集 36→40 字，16/24 px 两张表同步）；`ui_lvgl.c` 新增 `s_lbl_welcome`（侧栏 (0,204) 宽 88 居中，16 px，0x4ADE80，默认隐藏）与 300 ms 线性淡入/淡出状态机（`WELCOME_HIDDEN/FADE_IN/SHOWN/FADE_OUT`，每步 `lv_obj_set_style_text_opa`，由 `ui_lvgl_task` 用 `now_ms` 步进，不用 lv_anim/lv_timer；开门淡入并保持，关门/立即关门/自动回锁淡出后隐藏，淡入淡出中途反转也可平滑衔接）；LVGL 对象 17→18。重新全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 2026-12-17 按用户要求移除蓝牙模块：删除 `HARDWARE/BT36/`（Keil 工程与包含路径同步移除）、`USART3_IRQHandler`、`app_auth` 的蓝牙任务与状态、事件源 `SRC_BT`、终端菜单 18/19 及蓝牙词条、LCD 侧栏"蓝牙在线/离线"标签与蓝牙文案（GBK 文案 93 条、界面字库子集 36 字）；其余功能（键盘、S50、指纹、LCD 按钮、串口终端、蜂鸣器、OLED、温湿度、RTC、5 s 回锁）全部保留且不受影响；重新全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 2026-12-17 蓝牙相关改动（收发闭环回显诊断、菜单 18/19、引脚/寄存器快照等）随后按用户要求整体移除，见下一条。
- **2026-12-17 晚③：FreeRTOS V11.3.1 移植**（由多智能体协作完成：内核/时基/日志/锁/任务拆分分别改造后由主控整合，独立整合测试智能体复验）。改动范围：
  1. 新增 `FreeRTOS/`（内核 V11.3.1 取自 `1214-queue-oled\freeRTOS`，RVDS ARM_CM4F 移植；仅 tasks/list/queue/heap_4/port 参与编译）+ `FreeRTOS/include/FreeRTOSConfig.h`（168 MHz、1000 Hz tick、`configMAX_PRIORITIES 7`、`configTOTAL_HEAP_SIZE 20 KB`、`configMINIMAL_STACK_SIZE 128`、互斥/递归互斥、`configUSE_TIMERS 0`、栈溢出检查 2、malloc 失败钩子、`configPRIO_BITS 4`、库最低 15 / 系统调用界限 5、`vPortSVCHandler→SVC_Handler` 等向量映射、`configASSERT`）。
  2. `SYSTEM/delay/delay.c` 重写：`delay_us` = DWT `CYCCNT` 忙等（惰性使能 TRCENA/CYCCNT，不依赖调试器、不再访问 SysTick 寄存器）；`delay_ms` = 调度器已启动时 `vTaskDelay`、未启动时忙等。
  3. `USER/stm32f4xx_it.c` 删除原空 `SVC_Handler/PendSV_Handler/SysTick_Handler`；`CORE/startup_stm32f40_41xxx.s` `Stack_Size 0x400→0x800`。
  4. 新增 `APP/app_log.c/.h`：`printf`/`putchar` 在包含它的应用文件里 `#undef` 后重定向到 `app_log_printf()`/`app_log_putchar()`（递归互斥锁内 `vprintf`，底层新增 `usart1_putc()` 轮询 TXE；调度器未启动直接输出）。`main.c`、`app_auth.c`、`app_terminal.c`、`door_fsm.c`、`app_env.c` 已包含。
  5. `APP/app_events.c` 改用 `taskENTER_CRITICAL/taskEXIT_CRITICAL`；`APP/app_store.c` 加递归互斥锁（`set_pwd/card_add/card_del/card_clear` 全程持锁，含会阻塞的 `delay_ms(6)` 页写）；`HARDWARE/ZW101/zw101.c` 加总线互斥锁（`identify_step/enroll_step` try-lock→`ZW_BUSY`，`handshake/delete_all/get_count/enroll_begin/cancel` 阻塞取锁，调度器启动前不加锁）；`app_auth.c` 的 `s_hint` 读写、`app_env.c` 的温湿度发布/读取改临界区。
  6. `USER/main.c` 重写：初始化顺序/打印不变；`NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4)`；`app_log_init()` 最先调用；`bsp_wdg_init()` 后创建 6 个任务（ui 5 / auth 4 / term 3 / oled 2 / env 6 / ctrl 1；栈 1024/512/512/384/384/384 字；周期 10/5/10/20/20/10 ms，见 §4.1）并 `vTaskStartScheduler()`；IWDG 由 ctrl 任务按 5 个工作线程 2.0 s 心跳窗口喂狗；定义栈溢出/malloc 失败钩子。
  7. `tools/update_keil.py` 增补（FreeRTOS 组、app_log.c、`..\FreeRTOS\include`）并重生成 `USER/TOUCH.uvprojx`；`lv_conf.h` 未改。
  8. 原有功能（方案 C 界面、「欢迎回家」淡入淡出、键盘密码、S50 卡/蜂鸣器/OLED 提示、ZW101 录入/识别、OLED 门状态牌、DHT11、AT24C02、中文编号菜单 0~17、5 s 自动回锁、IWDG）全部保持不变。
  9. 独立复验：全量重建 0 Error / 18 条 LVGL 告警；`Program Size: Code=242976 RO-data=79416 RW-data=1540 ZI-data=99572`（最终修复版）；静态审计（中断/ISR 不调 API、锁与锁序、任务实时性、看门狗窗口、堆预算、LVGL 单任务约束、map 符号、文档一致性）**无 blocker**；审计提出 1 项 major（`zw_send()` 帧发送可被高优先级任务在字节间抢占）与 m1~m7 次要项：**M1、m1、m2、m3、m4、m7 已全部修复并重新编译**——`zw_send()` 字节发送加 `vTaskSuspendAll()/xTaskResumeAll()`；`app_auth_fp_enroll_begin()` 改为先 `zw101_enroll_begin()` 再置 `s_fp_enroll`；`terminal_task()` 每次调用只处理一行命令；`WDG_HB_TIMEOUT_MS` 2500→2000；`TASK_STACK_CTRL` 256→384 字；过时注释同步；m5（只读 getter 无锁）与 m6（临界区内 sprintf）评估为可忽略保留，n1~n9 无需处理。
- 2026-12-17 晚④：指纹陌生指纹 OLED 反馈——`APP/app_auth.c` 的 `fp_task()` 在 `ZW_FAIL` 分支（Search 返回 `0x09` 未找到模板，或 GenChar 拒绝）调用 `app_oled_show_alert(UI_STR_ERR_RECOG, now_ms, OLED_ALERT_MS)`，OLED 第 2~4 页居中显示 24 px「识别错误」约 2 s 后自动恢复当前门状态；提示行仍为 `FP FAIL`，终端打印 `[指纹] 指纹不匹配，验证未通过`，不触发开门、舵机不动、无蜂鸣器；与未授权卡共用同一 `UI_STR_ERR_RECOG` 常量指针，重复按压只延长 `s_alert_until` 不重绘字形（无闪烁）；识别失败冷却 1.2 s 不变。重新全量编译 0 Error / 18 条 LVGL 原有 Warning，新增代码 0 告警。
- 硬件测试用例见 `TEST_CHECKLIST.md`（上电前检查、启动日志、开锁通道、自动回锁、OLED/LCD 核对、终端命令逐条、断电保存、流畅性观察、**§12 FreeRTOS 移植验收项**、故障排查）。

**未做（需你上板确认）**
- 未烧录、未上板实测：舵机角度与门锁机构配合、DHT11 实际读数、指纹/刷卡实机联调、触摸坐标对齐、真实帧率与手感均以 `TEST_CHECKLIST.md` 实测为准，本记录不声称已通过。
- FreeRTOS 版本特有的待上板确认项（详见 `TEST_CHECKLIST.md` §12）：启动日志与裸机版逐条一致；6 个任务全部存活（LED1 500 ms 心跳持续、UI 触摸/按键/刷卡/指纹/OLED/终端均正常）；并发场景（终端菜单 9/10 阻塞查询期间触摸+键盘+刷卡仍流畅、EEPROM 保存期间刷卡、快速连续事件下 OLED 提示）；看门狗正常运行时**不得**出现意外复位（心跳窗口 2.0 s、IWDG 标称 4 s）；无栈溢出钩子触发（表现为 ~4~7 s 静默重启）；长时间（≥30 min）运行无偶发指纹超时/录入失败（`zw_send()` 已加 `vTaskSuspendAll()` 保护；若仍偶发请记录反馈）。
