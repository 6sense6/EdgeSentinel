# 矿用设备状态监测终端（EdgeSentinel）设计文档

> 版本 v2.6 · 2026-12-14 · 面试可讲透 + 面试后可持续升级的系统级项目
> 运行环境：VMware + Ubuntu 虚拟机，零硬件，`i2c-stub` 全程模拟传感器总线
>
> **v2.6 变更要点**：项目品牌名由 `HT-Monitor`（原为对标"海图"业务而起）统一改为 **EdgeSentinel**，替换文档标题、MODULE_AUTHOR/DESCRIPTION、注释与脚本共 20 处；技术内容无变化。
>
> **v2.5 变更要点**（命名规范：去掉 ht_ 前缀，按功能命名）：
> 1. 模块/目录：`temp_sensor` / `accel_sensor` / `watchdog` / `thermal_guard` / `sensor_core`
> 2. 用户态：`sensor_ctl`（测试工具）、`collector`（采集守护进程）
> 3. 设备节点 `/dev/temp_sensor`，sysfs class `sensors`（`/sys/class/sensors/`）
> 4. 共享头文件 `include/temp_reading.h`，结构体 `struct temp_reading`
> 5. Ubuntu 工作目录统一为 `~/monitor-terminal`
>
> **v2.7 变更要点**（Day 1 实跑验证，补 6.8 probe 签名差异 + 修正验证顺序）：
> 1. `i2c_driver.probe` 在 6.8 是单参数 `int (*probe)(struct i2c_client *)`，非 5.x 的双参数 `(client, id)`——temp_sensor.c 与 §4.1.7 示例代码同步修正（原编译报 `incompatible-pointer-types`）
> 2. 版本差异表（§13「内核版本铁律」）补 probe 一条
> 3. verify.md 验证顺序修正：原「先绑定再 i2cset」必撞 `Device or resource busy`（驱动 probe 占用地址后 i2c-dev 无法再写），改为「delete_device → i2cset 注入 → new_device → sudo sensor_ctl」
>
> **v2.4 变更要点**（工作流改为 SSH 直连，废弃 VM 共享目录方案）：
> 1. 开发目录改为 Ubuntu `~/monitor-terminal`，用 VS Code Remote-SSH 直接编辑
> 2. Windows ↔ Ubuntu 传输改用 Xftp（SFTP）/ `scp`，Windows 目录仅作备份
> 3. 更新 docs/WORKFLOW.md、docs/ENV_SETUP.md、verify.md、rules/embedded-linux.md
>
> **v2.3 变更要点**（底层框架优化，见 §13）：
> 1. temp_sensor.c 适配 Linux 6.8（`class_create` 单参数、`remove` 返回 void）
> 2. temp_sensor.c 按 7 节重新组织（传感器IO层/cdev层/i2c框架层/模块生命周期），为 L2 提取 sensor_core 留"手术标记"
> 3. 新增 `.gitignore`、根 `Makefile`（`make all/clean/checkpatch`）
> 4. 新增 `include/temp_reading.h` 共享 ABI 头文件
> 5. 新增 §13 底层框架与编码约定（供新对话快速拾起项目）
>
> **v2.2 变更要点**（相对 v2.1，质疑者交叉审查 14 条修正）：
> 1. **thermal_guard 补 platform device 实例化**：虚拟环境 `platform_device_register_simple` 手动注册纯逻辑设备，真实板子 DT 生成（§4.3，Q1）；
> 2. **thermal_guard 两段式因果链补完整**：导出函数内部持 mutex → 锁被占用时睡眠 → 软中断上下文禁止睡眠（§4.3，Q2）；
> 3. **补 read 返回结构体 `struct temp_reading`**：`{s64 ts_us; s32 milli_c}`，用户态 ABI 定义 + 带内核时间戳的理由（§4.1.4，Q3）；
> 4. **补 sysfs 标准写法**：`DEVICE_ATTR_RO/RW` + `attribute_group` + `ATTRIBUTE_GROUPS`（§4.1.4，Q4）；
> 5. **日志级别修正**：thermal CRITICAL 从 `dev_emerg` 降为 `dev_crit`，`dev_emerg` 留给 85°C EMERGENCY（§4.3，Q5）；
> 6. **补"复位 vs 降载"口径对比**：看门狗救死机（panic）、过热保护救过载（降载告警），本质动作不同（§4.2/4.3，Q6）；
> 7. **标注 devm_ 举例性质**：temp_sensor 是 I2C 传感器只用 `devm_kzalloc`，`devm_ioremap`/`devm_request_irq` 是通用举例非必用（§4.1.7，Q7）；
> 8. **ADR 表加"面试优先级"列**：★主讲 4 条（#2/#5/#9/#14）+ 备查 11 条（§10，Q8）；
> 9. **checkpatch 写进验收标准**：Day 1-2 实际跑并清零 warning，ADR#15 定位为"做了才算数"（§9，Q9）；
> 10. **probe 骨架标注"设计预期"**：L0 Day 1-2 才实跑，面试早于此时诚实说明（§4.1.7，Q10）；
> 11. **补模块注册入口三件套**：`module_i2c_driver` + `MODULE_DEVICE_TABLE` + `MODULE_LICENSE`（新增 §4.1.6，Q11）；
> 12. **probe 范式提升为通用规范**：原 §4.1.6 → §4.1.7，标注所有驱动都遵循（Q12）；
> 13. **看门狗 panic 前 del_timer**：timer 回调用非 sync 版避免死锁（§4.2，Q13）；
> 14. **故事一教训 pr_info → dev_info**：与 ADR#12"不用裸 pr_"一致（§11.4，Q14）；
> 15. **§11.3 Q&A 补 8 条新追问答案**：read 结构体、platform device、thermal 两段式因果、devm_ioremap 澄清、panic 清理、日志级别、复位 vs 降载。
>
> **v2.1 变更要点**（相对 v2.0，交叉审查修正）：
> 1. **日志 API 统一为 `dev_*` 系列**：thermal 从 `pr_warn/pr_emerg` 改为 `dev_warn/dev_crit`（带设备上下文，符合内核日志规范；级别在 v2.2 进一步修正）；
> 2. **补 `copy_to_user` 返回值检查**：非零返回 `-EFAULT`，面试高频追问点；
> 3. **补 probe 错误处理范式**：`devm_*` 资源管理 + goto 逆序清理（§4.1.6），面试讲 probe 的标准答案；
> 4. **补 checkpatch / API 核实**：风险表 + ADR 新增工程规范条目；
> 5. 阈值单位统一为毫摄氏度；看门狗 minor 说明；串口/TLV 帧头区分。
>
> **v2.0 变更要点**（相对 v1.0）：
> 1. 引入"最小闭环 vs 完整蓝图"双轨制——面试前只做 temp_sensor + collector + server 三件套，其余为设计已备、面试时讲演进规划；
> 2. 修正并发模型：定时器回调是软中断上下文**不能做 I2C 传输**，改为 `timer_list`（触发）+ `work_struct`（采样）两段式，mutex 只在进程上下文持有；
> 3. 补中断路径声明与 DTS 示例；
> 4. 看门狗超时动作从"日志+uevent"改为 `panic()`，语义接近真实复位；
> 5. Debug 故事重写为"绕弯路"版，体现真实排查过程；
> 6. 落地路径重排为 3 天冲刺 + 后续升级。

---

## 1. 项目定位与边界

### 1.1 产品形态

装在矿下设备上的"健康黑匣子"。持续采集温度 / 振动，本地判异，看门狗保活，过热自动告警，数据打包上报地面平台。对标海图"矿用本安设备状态监测"业务场景。

### 1.2 一句话架构

`i2c-stub 虚拟传感器 → 内核驱动（温度为核心，看门狗/过热保护为协同）→ 采集守护进程 → TCP 上报服务器`。

### 1.3 分阶段交付策略（最重要，先读这个）

本设计文档是**完整蓝图**，但面试前只落地最小闭环。这是对"还没写过字符设备 + 面试在 12/15-19 + 没有开发板"这三个约束的诚实回应。

| 轨道 | 范围 | 何时做 | 面试怎么讲 |
|---|---|---|---|
| **L0 最小闭环**（面试前必须做完） | temp_sensor 单驱动（cdev + timer/work 采样 + 阻塞/非阻塞 + poll + sysfs）+ collector + TLV + server | 12/14-16，3 天 | 现场演示完整数据流，讲透一条链路 |
| **L1 驱动协同**（面试前尽量做，做不完就讲设计） | watchdog（misc + ioctl + panic）+ thermal_guard 简化版（timer + sysfs 阈值） | 12/16-17 buffer 天 | 做完就演示；没做完拿本文档讲设计与 ADR |
| **L2 核心层重构**（面试后） | 把 temp_sensor 的公共逻辑抽成 sensor_core，再加 accel_sensor 只填 ops | 拿到 offer 后 | "我的演进规划：先跑通单模块，再重构分层" |
| **L3 扩展**（面试后） | EXT-1 串口帧引擎（中断 + workqueue）、EXT-2 升级状态机、regmap/IIO/thermal 子系统规范化 | 长期 | 对标海图"采集+视频+远程运维"业务 |

**核心原则**：先做一个模块讲透，比做四个模块都半成品强。设计文档不删，面试时拿出来讲"完整规划 + 我先做了哪一截"，反而是加分项。

### 1.4 三个卖点（面试语言）

1. **一条完整数据链路讲透**：从 i2c-stub 寄存器注入 → 内核 timer/work 采样 → 等待队列唤醒 → 用户态阻塞读 → TLV 组帧 → TCP 断线重连 → 服务端落盘，每一环都能讲原理、能现场演示、能给代码。
2. **JD 关键词在真实链路中落地**：I2C 子系统、字符设备、设备匹配、内核定时器、workqueue、阻塞/非阻塞、poll、并发（mutex + 上下文规则）、ioctl、sysfs、调试方法（dmesg / i2c-tools / ftrace 故事）——不是背概念，是用真实代码实现的。
3. **可升级架构有设计文档**：核心层重构、看门狗、过热保护、串口帧引擎、固件升级状态机都有详细设计，面试讲"演进规划"有据可依。

### 1.5 边界声明（诚实，面试主动说）

本项目在 `i2c-stub` 上验证**驱动框架正确性与数据链路逻辑**；以下差异以 datasheet / 原理图角度补讲：

- **电气时序**：clock stretching、NAK/总线仲裁、上拉电阻选型、信号完整性——i2c-stub 不模拟，讲 datasheet 规范。
- **中断**：i2c-stub **不产生中断**，所以采样用定时器轮询。真实传感器（带 data-ready 中断的）会走 `request_irq` + threaded irq / workqueue 上下半部，我已准备中断路径代码骨架与讲法（见 4.7 节）。EXT-1 串口帧引擎是展示中断能力的模块。
- **功耗**：本安型设备的功耗预算、时钟门控、低功耗模式——虚拟环境不涉及，讲设计约束与 PM runtime 框架。

---

## 2. 系统总体架构

### 2.1 完整蓝图架构

```
┌─────────────────────────────────────────────────────────┐
│ 服务端  server/  (TCP 收包 → 解析 → CSV/打印)            │
└───────────────────────────▲─────────────────────────────┘
                            │ TLV 帧 (TCP)
┌───────────────────────────┴──────────────────────────────┐
│ 用户态  collector                                       │
│  · epoll 采集线程：/dev/temp_sensor（/dev/accel_sensor）阻塞读   │
│  · 喂狗线程：ioctl(WDIOC_KEEPALIVE) 周期喂狗  [L1]       │
│  · 上报线程：组 TLV → 断线入环形缓冲 → 重连重放          │
│  · 监听 uevent：thermal 告警事件 → 告警帧优先上报 [L1]   │
└───────────────────────────▲──────────────────────────────┘
                            │ 字符设备 / sysfs / uevent / ioctl
┌───────────────────────────┴──────────────────────────────┐
│ 内核层                                                    │
│  [L2] sensor_core  传感核心：采样框架 + 等待队列 + cdev  │
│    ├─ temp_sensor    温度驱动 (0x48) ── EXPORT 导出读数      │ ★L0 核心
│    └─ accel_sensor   加速度驱动 (0x53)                [L2]   │
│  watchdog        看门狗驱动 (misc + ioctl + panic)  [L1]   │
│  thermal_guard    过热保护 (timer + sysfs 阈值)      [L1]   │
│  [L3] uart_frame  串口帧引擎（中断+workqueue，接网关） │
│  [L3] firmware_upgrade     固件升级状态机（接 OTA）            │
└───────────────────────────▲──────────────────────────────┘
                            │ SMBus byte read
┌───────────────────────────┴──────────────────────────────┐
│ 虚拟硬件  i2c-stub (i2c-N)                                │
│  0x48 虚拟温度寄存器  0x53 虚拟三轴加速度寄存器           │
│  注入手段：i2cset / debugfs 直接改寄存器值                │
└───────────────────────────────────────────────────────────┘
  ★ = 面试前必须做完   [L1]/[L2]/[L3] = 后续阶段
```

### 2.2 L0 最小闭环架构（面试前实际做的）

```
┌──────────────────────────────┐
│ server/server.c  (TCP→CSV)   │   C 单文件，~80 行
└───────────────▲──────────────┘
                │ TLV
┌───────────────┴──────────────┐
│ collector                   │   epoll 读 /dev/temp_sensor
│  + 环形缓冲 + 断线重连        │   复用网关 v1 代码
└───────────────▲──────────────┘
                │ read() 阻塞/非阻塞 + poll
┌───────────────┴──────────────┐
│ temp_sensor.ko                    │   ★ 唯一的内核模块
│  timer(500ms) → work → SMBus  │
│  读 → 缓存(mutex) → wake_up   │
│  cdev + sysfs + poll          │
└───────────────▲──────────────┘
                │ i2c_smbus_read_byte_data
┌───────────────┴──────────────┐
│ i2c-stub  0x48                │   i2cset 注入温度值
└──────────────────────────────┘
```

### 2.3 数据流主线（面试按这条讲）

`寄存器值(0x48) → i2cset 注入 → temp_sensor 定时器触发 work → work 中 SMBus 读 → mutex 保护写缓存 → wake_up 等待队列 → 用户态 collector 阻塞读 → TLV 组帧 → TCP → 服务器`。

**关键讲点**：定时器回调只做 `schedule_work()`，真正的 SMBus 读在 workqueue 进程上下文做——因为 I2C 传输会睡眠，定时器回调是软中断上下文不能睡眠。这是"上下文规则"的真实应用，不是背概念。

---

## 3. 仓库目录规划

```
monitor-terminal/                    # 项目根（Windows 备份目录 / Ubuntu ~/monitor-terminal）
├── .gitignore                       # 构建产物忽略规则
├── Makefile                         # 顶层构建入口（make / make clean / make checkpatch）
├── DESIGN.md                        # 本文档（蓝图，放项目根）
├── README.md                        # 快速开始
├── verify.md                        # 当前任务验证步骤（覆盖更新）
├── include/
│   └── temp_reading.h               # 内核/用户态共享 ABI 结构体
├── kernel/
│   ├── temp_sensor/                 # ★L0 温度驱动（面试前核心）
│   │   ├── temp_sensor.c
│   │   ├── temp_sensor.dts          # DTS 示例（虚拟环境不用，面试讲）
│   │   └── Makefile
│   ├── watchdog/                    # [L1] 看门狗驱动（待建）
│   ├── thermal_guard/               # [L1] 过热保护驱动（待建）
│   ├── sensor_core/                 # [L2] 重构后的传感核心层（待建）
│   │   └── include/sensor_core.h
│   ├── accel_sensor/                # [L2] 加速度驱动（待建，只填 ops）
│   └── ext/
│       ├── uart_frame/README.md     # [L3] 串口帧引擎设计（待写）
│       └── firmware_upgrade/README.md  # [L3] 升级状态机设计（待写）
├── user/
│   ├── sensor_ctl/                  # ★L0 命令行测试工具
│   │   ├── sensor_ctl.c
│   │   └── Makefile
│   └── collector/                   # ★L0 采集守护进程（Day 3）
├── server/                          # ★L0 最简 TCP 接收（C，~80 行，Day 3）
│   └── server.c
├── scripts/
│   ├── setup_env.sh                 # 装依赖 + 造虚拟 I2C 总线 + 冒烟测试
│   ├── check_env.sh                 # 环境自检（PASS/WARN/FAIL）
│   ├── mount_share.sh               # [已弃用] VMware 共享目录方案（历史备选）
│   ├── run_test.sh                  # 待写：端到端冒烟
│   └── inject_temp.sh               # 待写：温度注入（逐步升温）
├── docs/
│   ├── WORKFLOW.md                  # 开发链路（VS Code Remote-SSH + Xshell/Xftp）
│   ├── ENV_SETUP.md                 # 环境准备清单
│   └── STUDY_MAP.md                 # 正点原子全书章节取舍
└── project_doc/
    └── request.md                   # 当前任务说明（覆盖更新，不堆历史）
```

> 服务端用 C 写（~80 行），与嵌入式技术栈一致。如需快速验证协议也可先用 Python 原型，但面试讲"服务端也是 C 实现，重点在内核和用户态"更聚焦。

---

## 4. 内核层详细设计

### 4.0 设备实例化方式（关键决策，先读这个）

虚拟环境**没有设备树**，`i2c-stub` 创建的 client 没有 OF 节点，所以匹配走 **i2c_device_id**（传统板级方式），设备通过 sysfs `new_device` 实例化：

```bash
sudo modprobe i2c-stub chip_addr=0x48,0x53     # 造虚拟 adapter + 模拟这两个地址
echo temp_sensor  0x48 | sudo tee /sys/bus/i2c/devices/i2c-N/new_device
echo accel_sensor 0x53 | sudo tee /sys/bus/i2c/devices/i2c-N/new_device
```

代码里**同时保留** `of_match_table`（真实板子用 DT compatible 匹配）。两种匹配都写、都讲——面试讲清"i2c_device_id 是客户端实例化匹配，of_match_table 是设备树匹配，真实硬件两者都生效"。

**DTS 示例**（虚拟环境不用，面试讲真实板子怎么挂）：

```dts
/* temp_sensor.dts — 真实板子上温度传感器的设备树节点 */
&i2c1 {
    status = "okay";

    temp_sensor@48 {
        compatible = "monitor,temp-sensor";
        reg = <0x48>;
        interrupt-parent = <&gpio1>;
        interrupts = <2 IRQ_TYPE_EDGE_FALLING>;   /* data-ready 中断 */
        monitor,interval-ms = <500>;
    };
};
```

面试讲法："虚拟环境用 `new_device` + `i2c_device_id` 实例化匹配；真实板子在 DTS 里写 `compatible` + `reg` + `interrupts`，内核解析 DT 生成 client，驱动 `of_match_table` 匹配。两条路径代码都保留了。"

### 4.1 temp_sensor 温度驱动（★L0 核心，面试前必须做完）

这是项目的**唯一必做内核模块**，内联全部机制。L2 阶段再把公共逻辑抽成 sensor_core。

#### 4.1.1 寄存器模型

自定义虚拟传感器协议（i2c-stub 可直接模拟）：
- `0x00` 温度整数，单位 0.1°C（如 `0x1F` = 3.1°C）——注入脚本注释里有换算
- `0x01` 状态/ID（只读）

#### 4.1.2 采样模型：timer + work 两段式（最重要的技术决策）

```
  timer_list 回调              work_struct 函数
  (软中断上下文)               (workqueue 进程上下文)
  ─────────────               ──────────────────
  schedule_work(&wk)    →     i2c_smbus_read_byte_data()  ← 可睡眠
  mod_timer(500ms)            mutex_lock(&data.lock)
                              data.value = scaled
                              mutex_unlock(&data.lock)
                              wake_up(&data.wq)
```

**为什么不能在 timer 回调里直接读 SMBus**：`i2c_smbus_read_byte_data()` 底层走 I2C adapter 驱动，可能因 clock stretching / 总线忙而睡眠（持有 adapter 的 mutex）。定时器回调运行在软中断上下文（`TIMER_SOFTIRQ`），**原子上下文禁止睡眠**。直接在回调里做 I2C 传输会导致调度器告警甚至死锁。

**两段式的好处**：timer 管"什么时候采"，work 管"怎么采"。上下文边界清晰，mutex 只在进程上下文持有，不需要 spinlock 保护数据路径。

> 面试讲点："这对应正点原子第 50 章（定时器）和第 51 章（下半部/workqueue）。我一开始想在 timer 回调里直接读 I2C，查内核文档发现 timer 是软中断上下文不能睡眠，改成 timer 触发 work、work 里做传输——这就是上下文规则的真实应用。"

#### 4.1.3 并发保护模型

| 共享数据 | 保护方式 | 所在上下文 | 理由 |
|---|---|---|---|
| 采样缓存值（temp milli°C） | `mutex` | work 函数 + read 路径都是进程上下文 | I2C 传输会睡眠，必须用可睡眠的锁 |
| 等待队列 `wq` | 无需额外锁 | 内置机制 | `wait_event` / `wake_up` 自身安全 |
| 采样开关 / 退出标志 | `atomic_t` | timer 回调 + exit 路径 | 跨上下文的简单标志，原子操作足够 |
| sysfs `interval_ms` | `mutex`（store 端） | sysfs store 是进程上下文 | 与 work 函数互斥访问定时器重调度 |

> **修正 v1.0 的错误**：v1.0 写"最新值存 atomic 或 mutex 保护的整型"——这个"或"是错的。定时器回调如果直接碰缓存值才需要 spinlock/atomic，但本设计回调只做 `schedule_work`，真正读写都在进程上下文，统一用 mutex 即可。如果面试官追问"为什么不用 spinlock 保护缓存"，答：因为 I2C 读路径会睡眠，spinlock 持有期间不能睡眠，必须用 mutex。

#### 4.1.4 字符设备接口

| 机制 | 实现 | 对应章节 |
|---|---|---|
| 设备注册 | `alloc_chrdev_region` + `cdev_init/add` + `class_create` + `device_create` | 第 40/42 章 |
| 阻塞读 | `wait_event_interruptible()`，work 里 `wake_up()` | 第 52 章 |
| 非阻塞读 | `O_NONBLOCK` 检查 → 无数据立即返回 `-EAGAIN` | 第 52 章 |
| poll 轮询 | `.poll` → `poll_wait()` 注册等待队列 + 返回 `POLLIN` | 第 52 章 |
| 用户态拷贝 | `copy_to_user`，只拷最新一条结构体；**检查返回值，非零表示拷贝失败（用户地址非法/缺页），返回 `-EFAULT`** | 第 40 章 |
| sysfs | `/sys/class/sensors/temp_sensor/current`（只读）、`interval_ms`（可写） | — |

**read() 返回的数据结构体（用户态 ABI，面试必答"读多少字节、怎么解析"）**：

```c
/* 用户态/内核态共享的 ABI 定义（放一个公共头文件，两边 include） */
struct temp_reading {
    s64 ts_us;      /* 采样时间戳（微秒，CLOCK_MONOTONIC），供 collector 组 TLV 的 timestamp */
    s32 milli_c;    /* 温度（毫摄氏度），与 sysfs/导出符号对齐 */
};
```

- read 一次返回**一个完整结构体**，长度固定为 `sizeof(struct temp_reading)`。用户态 `read(fd, &rd, sizeof(rd))` 直接解析。
- 选择带时间戳（而非只返温度值）的理由：采样发生在内核（timer 触发），时间戳在内核 work 里打点最准（`ktime_get_real_ts64` / `ktime_get_boottime`），用户态拿到的已经是"内核采样时刻"，上报 TLV 时不需要用户态再补时间——这对应 ADR#1"采样放内核"的精度优势。
- 返回最新一条 + 无数据时阻塞/`-EAGAIN`：用户态不会读到半条或旧值（mutex 保护缓存，拷贝时持有锁）。

**sysfs 属性怎么创建（标准写法，不手写虚构函数）**：

```c
/* 属性定义：DEVICE_ATTR 宏自动生成 show/store 函数 */
static DEVICE_ATTR_RO(current);        /* 只读，show 返回最新温度 */
static DEVICE_ATTR_RW(interval_ms);    /* 可读写，store 里 mod_timer 重调度 */

static struct attribute *temp_sensor_attrs[] = {
    &dev_attr_current.attr,
    &dev_attr_interval_ms.attr,
    NULL,
};
ATTRIBUTE_GROUPS(temp_sensor);             /* 生成 temp_sensor_groups[] */

/* 挂到设备：device_create_with_groups() 或 class 的 default_groups */
```

- 面试讲点：`DEVICE_ATTR_RO(current)` 展开成 `dev_attr_current` + `current_show()`；`ATTRIBUTE_GROUPS` 自动生成 `temp_sensor_groups` 数组；通过 `device_create_with_groups(&client->dev, ..., temp_sensor_groups)` 或给 class 设 `default_groups` 一次性把属性组挂上，内核自动在 sysfs 建目录+文件。`interval_ms` 的 `store` 里做 `mod_timer` 重调度（与 work 函数互斥访问，见 4.1.3）。

#### 4.1.5 导出符号（供 L1 thermal_guard 跨模块调用）

```c
int temp_sensor_get_milli_c(void);    /* 返回最新温度（毫摄氏度） */
EXPORT_SYMBOL_GPL(temp_sensor_get_milli_c);
```

**模块依赖顺序**：先 `insmod temp_sensor.ko` 再 `insmod thermal_guard.ko`。thermal_guard 在 probe 时调用 `temp_sensor_get_milli_c()`，若符号不可得则 probe 失败——这是讲"模块依赖与符号导出"的真实场景。

#### 4.1.6 模块注册入口（驱动怎么挂到 i2c 总线，面试必答）

```c
static const struct i2c_device_id temp_sensor_id[] = {
    { "temp_sensor", 0 },        /* 名字 = new_device 实例化的匹配钥匙 */
    { }
};
MODULE_DEVICE_TABLE(i2c, temp_sensor_id);

#ifdef CONFIG_OF
static const struct of_device_id temp_sensor_of_match[] = {
    { .compatible = "monitor,temp-sensor" },   /* 真实板子 DT compatible 匹配 */
    { }
};
MODULE_DEVICE_TABLE(of, temp_sensor_of_match);
#endif

static struct i2c_driver temp_sensor_driver = {
    .driver = {
        .name = "temp_sensor",
        .of_match_table = of_match_ptr(temp_sensor_of_match),
    },
    .probe    = temp_sensor_probe,
    .remove   = temp_sensor_remove,
    .id_table = temp_sensor_id,
};
module_i2c_driver(temp_sensor_driver);   /* 展开成 module_init/module_exit 注册/注销 i2c_driver */

MODULE_LICENSE("GPL");
MODULE_AUTHOR("...");
MODULE_DESCRIPTION("EdgeSentinel temperature sensor driver");
```

- 面试讲点：`module_i2c_driver()` 宏自动生成 `module_init`/`module_exit`，`insmod` 时把 `i2c_driver` 注册到 i2c 总线，总线遍历已实例化的 client（`new_device` 造的）做 `id_table` 名字匹配 → 命中即调 probe。`MODULE_DEVICE_TABLE` 是让 `depmod` 能生成别名、modprobe 能自动加载的依据。
- 这段是"驱动怎么挂上总线"的直接答案，和 §4.0 的实例化方式、§11.3 的"probe 何时被调用"串成一条完整逻辑。

#### 4.1.7 probe 错误处理与资源管理（面试必问的工程规范）

> **注意**：本节是**所有驱动的通用编码规范**（temp_sensor / watchdog / thermal_guard / accel_sensor 的 probe 都遵循），只是借 temp_sensor 举例。这是"设计预期代码"，L0 Day 1-2 才实际写出来并跑通验证——面试若在 Day 1 前后被问"这段跑过吗"，诚实说明"这是规范设计，正在落地"。

probe 是驱动初始化入口，每一步都可能失败。内核现代驱动的标准范式是 **`devm_*` 资源管理 + goto 错误跳转**：

```c
static int temp_sensor_probe(struct i2c_client *client)
{
    struct temp_sensor_data *data;

    data = devm_kzalloc(&client->dev, sizeof(*data), GFP_KERNEL);
    if (!data)
        return -ENOMEM;                 /* devm_kzalloc 失败直接返回，无需清理 */

    data->client = client;
    i2c_set_clientdata(client, data);
    mutex_init(&data->lock);
    init_waitqueue_head(&data->wq);

    /* devm_ 系列自动管理：设备移除时内核自动释放，无需手动 free。
     * 注意：temp_sensor 是 I2C 传感器，实际只用到 devm_kzalloc。
     * devm_request_irq（虚拟环境无中断，不涉及）、devm_ioremap（MMIO 映射，
     * 用于 platform/PCI 的内存映射寄存器，I2C 传感器不涉及）——下面这些只是
     * devm_ 系列的"通用举例"，不是 temp_sensor 的必用项，别在面试里说"temp_sensor 用了 ioremap"。 */

    /* cdev + device_create + sysfs 非 devm，需要 goto 清理 */
    int ret = temp_sensor_register_cdev(data);      /* cdev_add + device_create */
    if (ret)
        goto err_cdev;

    ret = temp_sensor_create_sysfs(data);           /* sysfs_create_group */
    if (ret)
        goto err_sysfs;

    /* 启动采样 */
    timer_setup(&data->timer, temp_sensor_timer_cb, 0);
    INIT_WORK(&data->work, temp_sensor_work_fn);
    mod_timer(&data->timer, jiffies + msecs_to_jiffies(500));

    dev_info(&client->dev, "temp_sensor probed at 0x%02x\n", client->addr);
    return 0;

err_sysfs:
    temp_sensor_unregister_cdev(data);
err_cdev:
    return ret;
}
```

**关键讲点（面试标准答案）**：

- **`devm_*` 优先**：`devm_kzalloc` / `devm_kmalloc` / `devm_ioremap` / `devm_request_irq` 绑定设备生命周期，设备移除（remove）时内核自动释放，不需要手动 `kfree`/`iounmap`/`free_irq`——减少遗漏释放导致的资源泄漏。这是现代内核驱动的资源管理范式。**但按需选用**：I2C 传感器用 `devm_kzalloc`；带 MMIO 的 platform/PCI 驱动才用 `devm_ioremap`；有中断才用 `devm_request_irq`（真实传感器带 data-ready 中断时 temp_sensor 也会加，虚拟环境没有所以 L0 不涉及）。
- **非 devm 资源用 goto 跳转清理**：`cdev_add` / `device_create` / `sysfs_create_group` 没有 devm 版本（或不合适），需要按注册逆序 goto 清理。标签命名 `err_功能`，跳转保证"已分配的都被释放"。
- **remove 里只需做非 devm 的逆序释放**：`sysfs_remove_group` → `device_destroy` → `cdev_del`。devm 的不管。
- **日志用 `dev_*`**：probe 里全程 `dev_info`/`dev_err`，不用裸 `printk`——带设备上下文，`dmesg` 里能看到是哪个设备报的。

> 面试讲点："probe 是面试必问环节。我用了 `devm_*` 系列做自动资源管理，非 devm 的用 goto 逆序清理。如果 probe 中途失败，已注册的资源按逆序回滚，不会泄漏。这是现代内核驱动的标准写法，正点原子书里用裸 kzalloc + 手动 free 是老范式，我按新内核规范来。"

### 4.2 watchdog 看门狗驱动（[L1] 面试前尽量做）

- 注册方式：**misc 设备**，minor 用 `WATCHDOG_MINOR`（130，标准 `/dev/watchdog` 的保留 minor）——第 57 章 MISC。用固定 130 是为了让用户态现成 watchdog 工具（`watchdog` 命令）能直接打开 `/dev/watchdog` 测试；若冲突则改 `MISC_DYNAMIC_MINOR` + 自定义设备节点。不用 dynamic 是因为标准 minor 是"对用户态工具的契约"。
- ioctl：`WDIOC_GETTIMEOUT / WDIOC_SETTIMEOUT / WDIOC_KEEPALIVE`（内核标准看门狗 ioctl，用户态可直接用现成 watchdog 工具测）。
- 内部：`timer_list`，默认 15s 超时；喂狗 = `mod_timer` 续期。
- **超时动作：`panic("watchdog: watchdog timeout - system reset triggered")`**。虚拟机 panic 后挂起/重启，语义最接近真实硬件复位。这比"日志+uevent"诚实——面试讲"真实看门狗超时就是复位，我用 panic 模拟这个语义，而不是假装超时了其实系统还活着"。
- **panic 前的清理（严谨细节，可能被追问"panic 前你做了什么"）**：timer 回调里先 `del_timer_sync(&data->timer)` 再 `panic()`，避免超时 timer 重复触发（虽然 panic 后系统停止不会再触发，但严谨写法是先停掉自己）。若 timer 回调里 `del_timer_sync` 会死锁（自己等自己），则用 `del_timer(&data->timer)` 即可——timer 回调上下文里用非 sync 版本。
- **与 thermal_guard 的"复位 vs 降载"口径**（见 §4.3 的对比说明）：看门狗救"死机"（复位），过热保护救"过载"（降载），本质动作不同。
- 演示注意：panic 后模块不会正常卸载、虚拟机需重启。演示前先 `rmmod watchdog`，或准备一个"故意不喂狗看 panic"的独立脚本。
- 上台词：矿用设备可靠性——"设备死机在井下就是一次下井人力成本，看门狗是本安设备最后的自救"。

### 4.3 thermal_guard 过热保护驱动（[L1] 简化版优先）

**L1 简化版**（面试前做，够讲够演示）：
- platform 总线驱动（纯逻辑设备）——覆盖第 54 章 platform。
- **platform device 怎么来（虚拟环境必答）**：虚拟环境没有 DT，不会自动生成 platform_device，需要手动注册纯逻辑设备。在独立模块 `init` 里调用 `platform_device_register_simple("thermal_guard", -1, NULL, 0)` 创建 platform_device，再由驱动 `of_match_table` 之外的 `platform_driver.id_table` 按名字匹配 → probe。真实板子上则在 DT 里写 `compatible = "monitor,thermal-guard"`，内核解析 DT 自动生成 platform_device。两条路径与 temp_sensor 的 i2c 实例化是对应的（都靠"名字匹配"）。
- 内部 `timer_list` + `work_struct`（同 temp_sensor 的两段式）每 2s 取一次温度。
  - **为什么也要两段式（因果链要讲完整）**：`temp_sensor_get_milli_c()` 内部要 `mutex_lock` 读采样缓存。虽然它只是读一个整数（极快、本身不睡眠），但**如果锁被 work 或 read 路径占用，`mutex_lock` 会睡眠等待**——timer 回调是软中断上下文，**禁止睡眠**。所以不能在 timer 回调里直接调导出函数，必须 schedule_work 到进程上下文再调。这才是"两段式"的根本原因，而不是"因为要调导出符号"这么表面。
- 两级阈值（sysfs 可配置，**阈值单位毫摄氏度，与 `temp_sensor_get_milli_c()` 导出值对齐**，sysfs 读写都用 milli°C）：
  | 级别 | 默认阈值 | 动作 |
  |---|---|---|
  | WARNING | 55000 milli°C (55°C) | `dev_warn(&pdev->dev, ...)` + sysfs `alarm=1` |
  | CRITICAL | 75000 milli°C (75°C) | `dev_crit(&pdev->dev, ...)` + sysfs `alarm=2` |
- **日志用 `dev_*` 系列（非裸 `pr_*`）**：thermal 是 platform 驱动，probe 后有 `struct device`，`dev_warn`/`dev_crit` 能附带设备名和驱动上下文，`dmesg` 里带 `[thermal_guard]` 设备标签，符合内核日志规范。
- **日志级别为什么是 warn/crit 而不是 emerg**：`dev_emerg`（KERN_EMERG）是"系统即将崩溃"的最高级别，在很多系统配置下会强制刷控制台、触发 console 锁。75°C 只是"该降载/该告警"，设备还在运行，用 `dev_crit` 就够；真正到 EMERGENCY（85°C，L1+ 增强版）那级才用 `dev_emerg`。级别对应严重程度，不能一上来就最高级。

**与 watchdog 的"复位 vs 降载"口径对比（面试可能追问"同样是紧急，为什么处理不同"）**：
- **看门狗超时 = 设备已死**（喂狗线程停了 = 系统卡死），唯一动作是复位（panic 模拟）。
- **过热告警 = 设备还活着**（还能跑，只是温度高了），动作是**分级降载/告警**（warn/crit/emerg 日志 + uevent 上报），不是复位。
- 一句话："看门狗救'死机'，过热保护救'过载'，两者的本质动作不同，所以一个 panic 一个只打日志发事件。"

**L1+ 增强版**（如果 buffer 天够）：
- 加 `kobject_uevent_env(KOBJ_CHANGE)` 发 `THERMAL_EVENT` uevent，collector Netlink 监听 → 告警帧优先上报。这是一条完整"内核→用户态事件"通道。
- 三级阈值（加 EMERGENCY 85000 milli°C / 85°C，动作 `dev_emerg` —— 这一级才是真正该用 emerg 的场景）。

**L3 规范化**：迁到标准 `thermal_zone_device_register()`，讲"我的手写驱动和内核 thermal 子系统的关系"。

### 4.4 sensor_core 传感核心层（[L2] 重构产物，面试后做）

**职责**：把 temp_sensor 跑通后的公共逻辑（timer+work 采样框架 + 等待队列 + cdev + poll）抽出来，传感器驱动只填 ops。

```c
/* include/sensor_core.h */
struct sensor_ops {
    const char               *name;        /* "temp_sensor" / "accel_sensor" */
    const struct i2c_device_id *id_table;  /* 设备匹配表 */
    u8                        cmd_reg;     /* 数据寄存器地址 */
    int  (*read_raw)(struct i2c_client *c);            /* 读原始值 */
    int  (*scale)(int raw, int *milli_unit);           /* 换算工程量（毫单位） */
};

/* 核心层提供：probe/remove 模板 + timer/work 采样 + 等待队列 + cdev + poll */
int  sensor_core_register_sensor(struct sensor_ops *ops);
void sensor_core_unregister_sensor(struct sensor_ops *ops);
```

**演进讲法**："我先写了完整的 temp_sensor，理解了采样/缓存/唤醒/cdev 每一个机制。然后发现加加速度传感器要重复这套逻辑，于是重构抽出 sensor_core，accel_sensor 只填 ops——现场演示加一个传感器只写 100 行。这是'先理解再抽象'的工程方法，不是一开始就过度设计。"

### 4.5 accel_sensor 加速度驱动（[L2] 核心层重构后）

- 寄存器：`0x10/0x11/0x12` = X/Y/Z 轴（有符号字节，单位 1/16 g）。
- 复用核心层，只填 ops。
- 一次读三轴：`i2c_smbus_read_i2c_block_data()`（块读，讲 SMBus block 传输）。

### 4.6 中断路径设计（虚拟环境不用，面试必讲）

i2c-stub 不产生中断，但 JD 要求"了解中断原理"。以下为**代码骨架 + 讲法**，面试时手写或口述：

```c
/* 真实传感器的 data-ready 中断处理路径 */
static irqreturn_t temp_sensor_irq_handler(int irq, void *dev_id)
{
    struct temp_sensor_data *data = dev_id;
    /* 上半部：只确认是自己的中断，调度下半部 */
    schedule_work(&data->irq_work);
    return IRQ_HANDLED;
}

static void temp_sensor_irq_work(struct work_struct *work)
{
    struct temp_sensor_data *data = container_of(work, ..., irq_work);
    /* 下半部：进程上下文，可做 I2C 读、持 mutex、wake_up */
    int raw = i2c_smbus_read_byte_data(data->client, data->cmd_reg);
    /* ... 同定时器 work 路径的缓存+wake_up ... */
}

/* probe 中注册：
 * request_irq(client->irq, temp_sensor_irq_handler,
 *             IRQF_TRIGGER_FALLING, "temp_sensor", data);
 *
 * 或更现代的 threaded_irq（内核自动创建线程做下半部）：
 * request_threaded_irq(client->irq, temp_sensor_irq_top, temp_sensor_irq_thread,
 *                      IRQF_TRIGGER_FALLING, "temp_sensor", data);
 */
```

**讲法**：上半部（硬中断上下文）只确认中断 + 调度下半部，不做任何睡眠操作；下半部（workqueue 或 irq thread，进程上下文）做 I2C 读 + 缓存 + 唤醒。对应正点原子第 51 章。threaded_irq 是更现代的方式，内核自动管理线程化，不需要手动 schedule_work。

**EXT-1 串口帧引擎是中断能力的实战模块**（见 4.7）。

### 4.7 [L3] uart_frame 串口帧引擎（面试后，展示中断能力的模块）

- 接口：`/dev/uart_frame`，阻塞读语义与 temp_sensor 统一，collector 无需改架构即可接入。
- 实现：socat 虚拟串口对 → 自写 tty 线路驱动。
- **核心机制：中断接收 + workqueue 解析**：
  - 串口 RX 中断（上半部）→ 字符入环形缓冲 → 帧头 `0xAA` 检测到后 schedule_work
  - 注：串口用单字节 `0xAA` 是**链路层帧头**（字节流同步用），与 §7 TLV 的双字节应用层帧头 `0x55 0xAA` 不同——串口帧解析后提取 payload 再走 TLV，两层职责分开
  - workqueue（下半部）→ CRC 校验 → 完整帧入 read 队列 → wake_up
- 对应第 51 章中断/上下半部，是中断能力的完整实战（定时器路径讲不了中断，这个模块补上）。
- README 写明接口契约，面试讲"演进规划 + 中断实战"。

### 4.8 [L3] firmware_upgrade 固件升级状态机

- sysfs 状态机：`/sys/devices/platform/firmware_upgrade/state` = `IDLE → RECEIVING → VERIFYING → READY → FAILED/ROLLBACK`。
- 预留数据通道与 mtdblock 模拟分区的写入接口；延续 CAN BootLoader 故事。

---

## 5. 用户态设计

### 5.1 collector 采集守护进程（★L0）

- 线程模型（L0 两线程，L1 加喂狗线程）：
  - **采集线程**：epoll 监听 `/dev/temp_sensor`（阻塞读被等待队列唤醒——正是驱动 poll 的消费方）；
  - **上报线程**：TLV 组帧 → TCP；断线 → 环形缓冲（复用网关 v1 的环形缓冲与重连代码）→ 重连后重放；
  - **喂狗线程** [L1]：5s 一次 `ioctl(WDIOC_KEEPALIVE)`；
  - **uevent 监听** [L1+]：Netlink KOBJ_CHANGE → 解析 `THERMAL_EVENT` → 告警帧插队优先上报。
- 本地缓存：断线期间数据落 `cache.log`，防进程重启丢数。

### 5.2 sensor_ctl 测试工具（★L0）

单文件 C 工具：读传感器、阻塞/非阻塞对比读、查看 sysfs 状态、（L1）喂狗——**面试现场可演示的操作入口**。

---

## 6. 服务端设计（★L0，C 实现）

`server/server.c`：单线程 TCP，解析 TLV → 校验 CRC → 终端打印 + 追加 `data.csv`。约 80 行 C，无外部依赖。与嵌入式技术栈一致。

> 如需快速验证协议正确性，可先用 Python 原型（`server.py`，~60 行），跑通后再用 C 重写。面试讲"服务端 C 实现，重点在内核和用户态"。

---

## 7. 数据链路协议（TLV）

```
帧格式（小端）:
┌──────┬──────┬───────┬─────────┬──────────────┬──────────┐
│ 0x55 │ 0xAA │ type  │ len(u16)│ payload      │ CRC16(u16)│
└──────┴──────┴───────┴─────────┴──────────────┴──────────┘
CRC 多项式 0x1021，覆盖 type+len+payload。
MAX_PAYLOAD = 256 字节（len 上限，防 fuzz/溢出）。
```

| type | 消息 | payload |
|---|---|---|
| 0x01 | HEARTBEAT | 设备 ID + 运行秒数 |
| 0x02 | TEMP_DATA | timestamp + milli°C (s32) |
| 0x03 | ACCEL_DATA | timestamp + X/Y/Z (s16×3) [L2] |
| 0x10 | WDT_STATUS | timeout(s) + expired 标志 [L1] |
| 0x11 | THERMAL_WARN | 级别 + 温度 [L1+] |
| 0x20 | UPGRADE_STATE | 预留（L3 启用） |

> CRC + 帧头是把他 CAN BootLoader / 网关协议经验直接搬过来——面试讲"协议设计复用我项目经验"。

---

## 8. 环境与命令手册（照抄可跑）

```bash
# 1) 环境（Ubuntu 虚拟机，一次性）
sudo apt install build-essential linux-headers-$(uname -r) i2c-tools
sudo apt install linux-modules-extra-$(uname -r)   # 若 modprobe i2c-stub 报找不到

# 2) 起虚拟传感器总线（重启后需重跑）
sudo modprobe i2c-dev
sudo modprobe i2c-stub chip_addr=0x48,0x53
i2cdetect -l                       # 找到 stub adapter，本机为 i2c-0
i2cdetect -y 0                     # 能看到 48 和 53

# 3) 实例化设备（名字 = 驱动 id_table 名，匹配的钥匙）
echo temp_sensor  0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
# echo accel_sensor 0x53 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device   # [L2]

# 4) 编译加载驱动
cd kernel/temp_sensor && make && sudo insmod temp_sensor.ko
dmesg | tail                       # 看到 probe 成功日志

# 5) 注入温度（Day 1 用 sensor_ctl 读原值）
i2cset -y 0 0x48 0x00 0x2a
./user/sensor_ctl/sensor_ctl /dev/temp_sensor   # Day 1：raw=0x2a
# Day 2 起：cat /sys/class/sensors/temp_sensor/current

# 6) 端到端（[Day 3] 待实现）
./server/server &                  # C 服务端
./user/collector/collector &       # 采集守护进程
tail -f data.csv                   # 看数据流
```

> i2c-stub 的寄存器也可经 debugfs（`/sys/kernel/debug/i2c-stub/`）查看/修改；注入脚本 `inject_temp.sh`（待写）将封装"逐步升温"的演示序列。

---

## 9. 落地路径与验收标准

**面试前主线：L0 三天冲刺 + L1 buffer**。日期基于面试 12/15-19 的假设，按最紧排（12/14 开始）。

| 阶段 | 日期 | 内容 | 验收标准（可演示） |
|---|---|---|---|
| **Day 1** | 12/14 | 学正点原子第 40/42 章 + 环境搭建 + temp_sensor 最简 cdev（能 open/read/write，先不加采样） | `insmod` 干净；`cat /dev/temp_sensor` 能读到手动注入的寄存器值；`i2cdetect` 看到 0x48；**跑 `checkpatch.pl --strict -f temp_sensor.c` 记录并清零 warning** |
| **Day 2** | 12/15 | 给 temp_sensor 加 timer+work 采样 + 阻塞/非阻塞 + poll + sysfs + 导出符号 | `sensor_ctl` 阻塞读随注入值变化；`O_NONBLOCK` 返回 EAGAIN；`poll` 有数据时返回；改 `interval_ms` 生效；**加完新代码再跑 checkpatch 保持零 warning** |
| **Day 3** | 12/16 | collector（epoll + 环形缓冲 + 断线重连）+ TLV + server.c + 端到端 | 杀掉 server → 重启 → 缓存补传不丢；`data.csv` 完整 |
| **Day 4** | 12/17 | Debug 故事打磨 + 讲稿演练 + （buffer 够则做 watchdog） | 能 3 分钟讲完整条数据流；能白板画架构图；watchdog 做完则演示 panic |
| **Day 5** | 12/18 | （buffer 够则做 thermal_guard 简化版）+ 模拟面试 | thermal_guard 做完则注入 75°C 看 `dev_crit` 日志 |
| **面试后 L2** | — | temp_sensor 重构抽 sensor_core + accel_sensor 只填 ops | 加传感器只写 ~100 行 |
| **面试后 L3** | — | uart_frame（中断实战）+ firmware_upgrade + regmap/IIO/thermal 规范化 | 串口注帧→collector 无改架构上报；子系统规范对接 |

**如果面试日期靠后（12/18-19）**：Day 4-5 做 watchdog + thermal_guard 简化版，L1 全做完。
**如果面试日期靠前（12/15-16）**：只做 Day 1-3 的 L0 最小闭环，watchdog/thermal_guard 拿设计文档讲。

---

## 10. 关键技术决策记录（面试必问，ADR 风格）

> **面试优先级**：15 条不用全背。面试官问"讲讲你的关键技术决策"时，挑 **★主讲** 的 4 条讲透（每条配一句"为什么"），其余是**备查**（被追问到时能答上来即可）。
> - **★主讲**：#2（timer+work 两段式）、#5（panic）、#9（先写再抽象）、#14（devm+goto）——这 4 条正好覆盖"上下文规则 / 可靠性语义 / 工程方法 / 资源管理"四个维度。
> - **备查**：其余 11 条，面试官具体问到某一点时再展开，不主动铺开。

| # | 决策 | 理由（面试答案） | 优先级 |
|---|---|---|---|
| 1 | 采样放内核定时器+work，不用户态轮询 | 采集周期精度不依赖进程调度；用户态睡眠被打断会丢拍；也为后续内核侧滤波/看门狗联动留口 | 备查 |
| 2 | **timer 回调只 schedule_work，SMBus 读在 work 里做** | timer 回调是软中断上下文（TIMER_SOFTIRQ），**禁止睡眠**；`i2c_smbus_read_byte_data` 底层持 adapter mutex 会睡眠。两段式：timer 管"何时"，work 管"怎么采"。这是上下文规则的真实应用 | ★主讲 |
| 3 | 缓存用 mutex 不用 spinlock | work 函数和 read 路径都是进程上下文、I2C 传输可睡眠；spinlock 持有期间不能睡眠。timer 回调不碰缓存（只 schedule_work），所以不需要 spinlock 保护数据路径 | 备查 |
| 4 | 字符设备 + sysfs 双通道 | 字符设备走批量数据流，sysfs 走状态/配置（cat 即调试）；uevent（L1+）走事件——三种用户态接口各司其职 | 备查 |
| 5 | 看门狗超时用 panic() 不用日志+uevent | 真实看门狗超时就是复位系统，panic 语义最接近；日志+uevent 假装超时其实系统还活着，面试官一问就露 | ★主讲 |
| 6 | 虚拟匹配用 i2c_device_id + new_device | i2c-stub 的 client 无 OF 节点；真实板子走 DT compatible，代码两种都保留，DTS 示例也备了 | 备查 |
| 7 | thermal 先手写不用 thermal_zone | 先手写 timer+work+sysfs 吃透链路；标准 thermal 子系统列为 L3 升级 | 备查 |
| 8 | copy_to_user 不用 memcpy | 用户指针不可直接解引用（缺页/非法地址），必须走带校验的拷贝接口 | 备查 |
| 9 | 先写完整 temp_sensor 再抽核心层（不一开始就抽象） | 先理解每个机制再重构，是"先理解再抽象"的工程方法；一开始就过度抽象是新手最常见的坑 | ★主讲 |
| 10 | 中断路径准备代码骨架但不实现 | i2c-stub 不产生中断，没法验证；但 JD 要求了解中断，所以准备 request_irq + threaded_irq 骨架 + EXT-1 串口模块作为中断实战（面试后做） | 备查 |
| 11 | 服务端用 C 不用 Python | 技术栈聚焦嵌入式 C；Python 可做协议原型但面试讲"C 实现"更一致 | 备查 |
| 12 | **日志用 `dev_*` 系列不用裸 `pr_*`** | `dev_info/dev_err/dev_warn/dev_crit` 带设备上下文（设备名、驱动名），`dmesg` 里能区分是哪个设备报的；裸 `pr_*` 没有 device 关联。probe 后有 `struct device` 的驱动一律用 `dev_*`（temp_sensor 用 `&client->dev`，thermal_guard 用 `&pdev->dev`） | 备查 |
| 13 | **`copy_to_user` 检查返回值** | 返回非零表示部分拷贝失败（用户地址非法/缺页不可修复），必须返回 `-EFAULT`。不检查就返回 success 会泄露内核数据或导致用户态读到半截数据——内核安全基本功，面试高频追问 | 备查 |
| 14 | **probe 用 `devm_*` + goto 清理** | `devm_kzalloc/devm_request_irq` 绑定设备生命周期自动释放，减少泄漏；非 devm 资源（cdev/device_create/sysfs）按注册逆序 goto 清理。现代内核驱动资源管理标准范式 | ★主讲 |
| 15 | **提交前跑 `checkpatch.pl --strict`** | 内核代码风格检查官方工具，catch 缩进/空格/行宽/宏定义等格式问题。**这条是"做了才算数"**——写进 §9 验收标准，L0 Day 1-2 实际跑、记录 warning 再清零，面试说"跑过"才有据可依 | 备查 |

---

## 11. 面试讲稿

### 11.1 30 秒电梯版

> "我做了一个矿用设备状态监测终端项目：i2c-stub 模拟传感器总线，内核侧温度驱动用定时器触发 workqueue 做 I2C 采样，字符设备支持阻塞/非阻塞读和 poll，用户态采集守护进程组 TLV 帧断线重连上报服务器。全程无开发板，在虚拟机上验证驱动框架正确性。设计文档里还有看门狗、过热保护、核心层重构和串口帧引擎的完整演进规划。"

### 11.2 3 分钟完整版（按数据流讲）

1. **硬件层**：i2c-stub 造虚拟 adapter，`new_device` 以驱动 id 名实例化 0x48——"这一步就是 i2c 设备匹配的钥匙。虚拟环境没有设备树，用 i2c_device_id 匹配；真实板子走 DT compatible，代码两种都保留了"。
2. **采样模型**（核心讲点）：定时器 500ms 触发，回调里只 `schedule_work`，work 里做 SMBus 读——"我一开始想在 timer 回调里直接读 I2C，查文档发现 timer 是软中断上下文不能睡眠，改成两段式。这是上下文规则的真实应用"。新值用 mutex 保护写缓存，`wake_up` 等待队列。
3. **字符设备**：read 支持阻塞（wait_event）与非阻塞（EAGAIN），poll 注册等待队列——"JD 里的阻塞/非阻塞我用真实数据链路实现了"。
4. **用户态**：epoll 消费 poll 唤醒、断线环形缓冲重放——"复用我工业网关 v1 的协议栈，这是我把它和内核打通的方式"。
5. **演进规划**：拿设计文档讲 watchdog（misc+panic）、thermal_guard（platform+阈值）、核心层重构（accel_sensor 只填 ops）、EXT-1 串口（中断实战）——"先做最小闭环讲透，再按规划升级"。
6. **调试**：两个真实 debug 故事（见 11.4）。

### 11.3 高频追问 Q&A

- **Q：probe 何时被调用？** 设备与驱动注册到 i2c 总线时，总线匹配（id_table 名或 DT compatible），匹配成功调 probe，拿 client 拿资源、初始化、注册设备接口。
- **Q：为什么 timer 回调里不能直接读 I2C？** timer 回调运行在软中断上下文（TIMER_SOFTIRQ），是原子上下文禁止睡眠。`i2c_smbus_read_byte_data` 底层走 adapter 驱动会持 mutex 睡眠（总线忙/clock stretching）。在原子上下文睡眠会导致调度器告警或死锁。所以 timer 只 schedule_work，I2C 读放 workqueue 进程上下文。
- **Q：为什么缓存用 mutex 不用 spinlock？** work 函数和 read 路径都在进程上下文，I2C 传输会睡眠，spinlock 持有期间不能睡眠，必须用 mutex。timer 回调不碰缓存（只 schedule_work），所以数据路径不需要 spinlock。如果 timer 回调需要碰标志位，用 atomic_t。
- **Q：两个驱动间怎么传数据？** temp_sensor `EXPORT_SYMBOL_GPL` 导出 `temp_sensor_get_milli_c`，thermal_guard 调用；注意模块加载依赖顺序（先 temp 后 thermal）。
- **Q：你的传感器没有中断吗？** i2c-stub 不产生中断，所以用定时器轮询。真实传感器带 data-ready 中断会走 `request_irq` + threaded_irq 或 workqueue 上下半部，我准备了中断路径代码骨架（见 4.6）。EXT-1 串口帧引擎是中断实战模块。
- **Q：虚拟和真实差在哪？** 时序（clock stretching）、NAK/总线仲裁、上拉电阻与电气、真实中断。讲清"框架逻辑虚拟已验证，电气时序我按 datasheet 补"。
- **Q：为什么看门狗超时用 panic？** 真实看门狗超时就是复位系统，panic 语义最接近。用日志+uevent 假装超时其实系统还活着，不诚实。
- **Q：probe 失败怎么清理资源？** 优先用 `devm_*`（`devm_kzalloc`/`devm_request_irq`），设备移除时内核自动释放；非 devm 资源（cdev_add/device_create/sysfs）用 goto 标签按注册逆序清理（`err_sysfs: → err_cdev:`）。这是现代内核驱动资源管理的标准范式。
- **Q：copy_to_user 返回非零怎么办？** 返回 `-EFAULT`。非零表示用户地址非法或缺页不可修复，部分拷贝的数据不完整，不能当成功返回——否则用户态读到半截数据或内核泄露。
- **Q：为什么日志用 dev_ 不用 pr_？** `dev_*` 系列带设备上下文（设备名、驱动名），`dmesg` 里能区分哪个设备报的；`pr_*` 是裸 printk 宏，没有 device 关联。probe 后有 `struct device` 的驱动一律用 `dev_*`。
- **Q：你的 read 返回什么数据，用户态怎么解析？** 返回一个固定结构体 `struct temp_reading { s64 ts_us; s32 milli_c; }`，长度 `sizeof` 固定，用户态 `read(fd, &rd, sizeof(rd))` 直接解析。带内核采样时间戳，上报 TLV 不用用户态补时间。
- **Q：thermal_guard 是 platform 驱动，虚拟机里 platform device 怎么来？** 虚拟环境没 DT，不会自动生成 platform_device，我在模块 `init` 里 `platform_device_register_simple("thermal_guard", -1, NULL, 0)` 手动注册纯逻辑设备，驱动按名字匹配 probe；真实板子 DT 写 compatible 自动生成。和 temp_sensor 的 new_device 实例化是对应的。
- **Q：thermal_guard 为什么也要 timer+work 两段式，导出函数不就是读个整数吗？** 因为 `temp_sensor_get_milli_c()` 内部要 `mutex_lock`。虽然读整数本身不睡眠，但锁被占用时 `mutex_lock` 会睡眠等待，而 timer 回调是软中断上下文禁止睡眠。所以必须 schedule_work 到进程上下文再调。
- **Q：temp_sensor 用 devm_ioremap 了吗？** 没有。`devm_ioremap` 是给 MMIO 内存映射寄存器用的（platform/PCI 驱动），temp_sensor 是 I2C 传感器，走 SMBus 读，实际只用 `devm_kzalloc`。文档里列 devm_ioremap/devm_request_irq 是 devm_ 系列的通用举例，不是 temp_sensor 的必用项。
- **Q：panic 之前你做了什么清理？** timer 回调里先 `del_timer(&data->timer)` 停掉超时定时器再 `panic()`，避免重复触发（timer 回调上下文用非 sync 版，避免自己等自己死锁）。
- **Q：thermal 的 75°C 为什么用 dev_crit 不用 dev_emerg？** 日志级别对应严重程度：75°C 是"该降载/告警"，设备还活着，用 `dev_crit` 就够；`dev_emerg` 是"系统即将崩溃"的最高级，会强制刷控制台，留给 85°C 的 EMERGENCY 那一级。一上来就 emerg 属于级别虚高。
- **Q：看门狗 panic 和 thermal 告警都是紧急事件，为什么处理不同？** 看门狗超时=设备已死（喂狗停了=系统卡死），唯一动作是复位；过热告警=设备还活着（还能跑），动作是分级降载告警。一个救"死机"一个救"过载"，本质不同。

### 11.4 两个 Debug 故事（重写版，体现真实排查过程）

**故事一：probe 悄无声息（绕弯路版）**

`insmod temp_sensor.ko` 返回 0 成功，但 `dmesg` 一条 probe 日志都没有，`/dev/temp_sensor` 也没出现。

**第一反应**：怀疑驱动代码 probe 函数写错了——回去查 probe 实现，加了 `dev_info(&client->dev, "probe entered\n")` 到 probe 第一行，重新编译加载，还是没输出。这说明 probe 根本没被调用。

**第二反应**：怀疑设备树——但马上想起来虚拟环境没有 DT。查 `of_match_table` 那条路径根本走不到。

**第三步**：查 `/sys/bus/i2c/devices/` 发现 client 确实存在（`new_device` 生效了），但 driver 没绑上去。对比 client name 和我 `id_table` 里的 name——发现实例化时写的是 `temp-sensor`（中划线），驱动 id_table 里是 `temp_sensor`（下划线）。一个字符的差别，i2c 总线 name 匹配是字符串精确比较。

**修正**：`echo temp_sensor 0x48 | tee .../new_device`（改成下划线），probe 秒进。

**教训**：i2c 匹配先看 name，虚拟环境没有 compatible 兜底，name 是唯一钥匙。排查时先确认 probe 有没有被调用（加 `dev_info(&client->dev, ...)` 到第一行），再往上追匹配环节——不要一上来就怀疑代码逻辑。

**故事二：温度永远是 0（分层定位版）**

驱动正常、`read()` 不报错，但读数恒 0。改注入值（`i2cset`）后重读，还是 0。

**第一反应**：怀疑驱动 read 路程——查 `i2c_smbus_read_byte_data` 调用，返回值非负（没报错），说明 I2C 传输成功了。那为什么是 0？

**第二反应**：怀疑 scale 换算——但 raw 值本身就是 0，不是换算问题。

**第三步**：用 `i2cget -y 3 0x48 0x00` 绕过驱动直接读总线——也是 0。到这一步定位清楚了：**问题不在驱动而在"传感器没数据"**。i2c-stub 的寄存器初值全 0，`new_device` 只是创建 client 不会写寄存器，必须 `i2cset` 注入才有值。

**修正**：`i2cset -y 3 0x48 0x00 0x2a` 注入后，驱动和 i2cget 都读到 0x2a。

**教训**：分层定位——先用手持工具（`i2cget`）绕过驱动直接读总线，把"总线/传感器问题"和"驱动问题"切开。如果 i2cget 也读到 0，说明问题在总线层或传感器没数据，不要动驱动代码。这是"先用工具定位层级，再动代码"的调试习惯。

**故事三：collector 空转，cache.log 被灌到 250 万帧（Day 3 实跑踩坑）**

Day 3 端到端联调，`server` 端疯狂刷屏打印同一条 `[TEMP]`（ts 恒为同一个值），几秒后 `server` 打印 `帧缓冲溢出，重置`，紧接着 `*** buffer overflow detected ***` 崩溃，collector 陷入 `Connection refused` 重试死循环。

**排查**：`server` 崩溃是表象，根因在 collector。驱动 `read()` 返回的是「最新缓存值」，**不清空、不消费**——这是电平触发语义下的致命组合：epoll 只要缓存有值就持续报 `EPOLLIN`，collector 的读循环于是**高速空转**，同一拍数据被重复组帧、重复上报。断线期间 `cache_append` 更把这个重复数据疯狂落盘，最终 `cache.log` 被灌到 251 万帧。

**修正**：采集线程读一次后 `usleep(400000)` 节流（略小于 500ms 采样周期，保证下次读到新拍）；同时把 server 的持久帧缓冲从 `TLV_MAX_FRAME*4` 加大到 `*64` 兜底。

**教训**：**「无消费语义的缓存读 + epoll 电平触发 = 高速空转」**。真实采集系统要么用「读后阻塞到新数据」的消费语义，要么驱动给采样加单调递增 seq 号让用户态判重，要么用户态按采样节奏节流。这是字符设备 read 语义设计的经典坑，面试讲「epoll 是电平触发不是边沿触发」时最有说服力的实例。

**故事四：`(void)` 强转压不掉 `warn_unused_result`（Day 3 编译踩坑）**

collector 里 `truncate(cache, 0)` 触发 `-Wunused-result` 警告。按习惯用 `(void)truncate(...)` 强转想压掉，结果警告依旧。

**排查**：`truncate` 在 glibc 里声明带了 `__attribute__((warn_unused_result))`，这个属性**不因 `(void)` 强转而消除**——`(void)` 只对普通「未使用返回值」告警有效，对 `warn_unused_result` 属性无效。

**修正**：改成真的接收并处理返回值：`if (truncate(g_cache, 0) < 0) perror("truncate cache.log");`。这既消除警告，又符合内核「检查所有可能失败的调用」的编码习惯。

**教训**：消除 `warn_unused_result` 不能靠 `(void)` 强转，要真实处理返回值——这反而逼你检查了一个本该检查的错误路径。

### 11.5 与海图业务的映射话术

- "看门狗 + 过热保护 + 断线缓存重传，都是围绕**矿用本安设备可靠性**设计的——设备在井下，一次死机就是一次人力成本。"
- "这个框架将来加串口帧引擎就是**边缘采集网关**，加固件状态机就是**远程运维节点**——正好是贵司'采集 + 视频 + 远程运维'业务里非视频那一半，我先用它把驱动功底打扎实。"

---

## 12. 风险与已知局限

| 风险 | 对策 |
|---|---|
| Ubuntu 内核缺 i2c-stub.ko | `linux-modules-extra-$(uname -r)`；仍缺则自编译该模块（本身又是一个"讲点"） |
| i2c-stub 只模拟 SMBus byte/word/block | 协议按 byte/block 设计，不模拟复杂时序——边界诚实声明 |
| i2c-stub 不产生中断 | 用定时器轮询；中断路径准备代码骨架 + EXT-1 串口模块做实战（面试后） |
| misc minor 130 与系统 watchdog 冲突 | 虚拟机通常无 hw watchdog；冲突则改用自定义 misc minor，讲"标准 minor 的意义" |
| 看门狗 panic 导致虚拟机重启 | 演示前先 rmmod watchdog；或用独立脚本演示 panic，与主线演示分开 |
| 内核版本差异（4.1.15 书 vs 虚拟机新内核） | 书是机理，本机是实践；差异点（如 `timer_setup` 签名、`request_irq` → `request_threaded_irq`）整理成"版本差异笔记"，反而是加分项 |
| 面试日期靠前 L1 做不完 | L0 最小闭环 3 天可完成；watchdog/thermal_guard 拿本文档讲设计与 ADR，不靠"做完"拿分 |
| 模块依赖顺序（thermal_guard 依赖 temp_sensor 符号） | 手动控制 insmod 顺序；或 thermal_guard probe 时检查符号可用性，失败则延迟重试 |
| 不确定内核 API 签名（版本差异） | 写代码前先 `grep -rn "函数名" /lib/modules/$(uname -r)/build/include/` 核实本机头文件，不靠记忆/网上旧代码（如 `timer_setup` 在 4.x→5.x 签名变了） |
| 代码风格不符合 kernel style | 提交前跑 `scripts/checkpatch.pl --strict -f *.c`，零 warning 再编译；checkpatch 报错也是"版本/API 变更"的线索 |

---

## 13. 底层框架与编码约定 (v2.3)

> 本节写给**新对话里的自己 / 接手此项目的人**。
> 目标：读完即可了解项目骨架、知道每个文件放哪、遵守哪些约定，不用重读全文档。

### 13.1 项目物理布局

```
monitor-terminal/                    ← Ubuntu 开发目录 ~/monitor-terminal（VS Code Remote-SSH）
│                                      Windows 桌面目录仅作备份（Xftp 拉回）
├── .gitignore                       ← 构建产物忽略规则
├── Makefile                         ← 顶层入口: make all / clean / checkpatch
├── DESIGN.md                        ← 本文件（蓝图）
├── README.md                        ← 快速开始
├── verify.md                        ← 当前任务验证步骤（覆盖更新）
├── include/
│   └── temp_reading.h               ← 内核/用户态共享 ABI 结构体
├── kernel/
│   ├── temp_sensor/                 ★ 温度驱动（Day1=cdev, Day2=+timer/work/sysfs/poll）
│   ├── watchdog/                    → L1 看门狗（misc+ioctl+panic）
│   ├── thermal_guard/               → L1 过热保护（platform+timer+阈值）
│   ├── sensor_core/                 → L2 提取的传感核心层
│   ├── accel_sensor/                → L2 加速度驱动（只填 ops）
│   └── ext/                         → L3 扩展设计（uart_frame / firmware_upgrade）
├── user/
│   ├── sensor_ctl/                  ★ 测试工具（命令行读传感器、演示阻塞/非阻塞/poll）
│   └── collector/                   → L0 Day3 采集守护进程
├── server/                          → L0 Day3 TCP 接收服务端（~80 行 C）
├── scripts/
│   ├── setup_env.sh                 ← 一键装包+造 i2c 总线+冒烟测试
│   ├── check_env.sh                 ← 环境自检（PASS/WARN/FAIL）
│   └── mount_share.sh               ← [已弃用] 历史备选，现行不用
├── docs/
│   ├── WORKFLOW.md                  ← VS Code Remote-SSH + Xshell/Xftp 链路
│   ├── ENV_SETUP.md                 ← 环境准备清单
│   └── STUDY_MAP.md                 ← 正点原子全书章节取舍
└── project_doc/
    └── request.md                   ← 当前任务说明（覆盖更新，不堆历史）
```

### 13.2 数据流主线（面试按这条讲）

```
i2cset 注入(0x48 reg 0x00)
    → i2c-stub 虚拟寄存器
    → temp_sensor.ko 定时器触发 work
    → work 中 i2c_smbus_read_byte_data
    → mutex 保护写缓存
    → wake_up 等待队列
    → collector 阻塞 read
    → TLV 组帧(0x55 0xAA + type + len + payload + CRC16)
    → TCP 断线重连上报
    → server.c 解析 → CSV 落盘
```

### 13.3 驱动代码内部分节规范（7 节模式）

每个内核模块的单文件（如 `temp_sensor.c`）按以下层次组织。节号不变，Day 1→Day 2→L2 只是在各节内**追加代码**，不重排结构。

| 节 | 内容 | 说明 |
|---|---|---|
| §1 | 头文件、`pr_fmt` | 不变 |
| §2 | 常量、`struct xt_data` | Day 2 在 struct 里追加 mutex/timer/work 等字段 |
| §3 | 传感器 I/O 层（读写寄存器） | L2 时此节变成 `sensor_ops` 回调 |
| §4 | 字符设备 fops（open/read/release/poll） | L2 时框架提供通用实现 |
| §5 | cdev 注册/注销工具函数 | L2 时搬到 sensor_core |
| §6 | i2c_driver 框架（probe/remove/match） | probe 只描述"做了什么"，工具函数在 §5 |
| §7 | 模块生命周期（init/exit） | L2 时 init/exit 移到核心层 |
| §8 | MODULE_LICENSE 等宏 | 不变 |

**分节的不变式**：每节边界用 `/* ── §N: xxx ── */` 标记；新增代码在对应节的已有代码之后追加（不插入到别节之间）；L2 提取时按节整块搬运。

**为什么不 Day 1 就拆多文件**：277 行拆文件是过度设计。分节提供同样的内部分界，但没有多文件跳转的成本。50 行一节切 5 个文件不如 7 个段落干净。

### 13.4 构建与验证工作流

```bash
# 在 Ubuntu 虚拟机内（VS Code Remote-SSH 终端 或 Xshell）：
cd ~/monitor-terminal

# 启动后第一步（i2c-stub 重启消失）
sudo modprobe i2c-dev
sudo modprobe i2c-stub chip_addr=0x48,0x53

# 实例化设备（驱动加载后）
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device

# 构建（从项目根）
make                    # 编译全部
make kernel             # 只编内核模块
make clean              # 清理
make checkpatch         # 代码风格检查（在虚拟机里跑）

# 旧习惯兼容：也可以 cd 到子目录 make
cd kernel/temp_sensor && make
```

### 13.5 首次部署与日常备份

**开发目录在 Ubuntu**：`~/monitor-terminal`，用 VS Code Remote-SSH 直接编辑，保存即生效，不需要传文件。

**首次部署**（Ubuntu 上还没有项目时）：用 **Xftp（SFTP）** 把 Windows 的 `monitor-terminal\` 代码包整个上传到 `~/monitor-terminal`，或用命令行：

```bash
# Windows PowerShell/cmd 执行（端口转发时加 -P 2222）
scp -r "C:\Users\sen\Desktop\job-hunting\Linux驱动\矿用设备状态监测终端\monitor-terminal\*" \
    senk@192.168.x.x:~/monitor-terminal/
```

需要上传的文件（均在 `monitor-terminal\` 下，文档不传）：

```
.                          ← .gitignore, Makefile, verify.md
include/temp_reading.h
kernel/temp_sensor/temp_sensor.c, Makefile, temp_sensor.dts
kernel/{watchdog,thermal_guard,sensor_core,accel_sensor,ext}/  空目录预留
user/sensor_ctl/sensor_ctl.c, Makefile
user/collector/  server/     空目录预留
scripts/setup_env.sh, check_env.sh, mount_share.sh
```

> DESIGN.md、README.md、docs/、project_doc/ 是项目文档，留在 Windows `矿用设备状态监测终端\` 根，不传 Ubuntu。

注意：
- 上传后统一换行：`dos2unix` 或 VS Code 切 LF；脚本补执行位 `chmod +x scripts/*.sh`
- 属主修正（若是 root 传的）：`sudo chown -R $USER:$USER ~/monitor-terminal`

**日常备份**（Ubuntu → Windows，每天收工一次）：Xftp 把 `~/monitor-terminal` 下载回 Windows 桌面目录（排除 `*.ko *.o *.cmd`），或：

```bash
# Ubuntu 终端执行（端口转发时 -e "ssh -p 2222"）
rsync -a --exclude='*.o' --exclude='*.ko' --exclude='*.cmd' --exclude='.*.cmd' \
    ~/monitor-terminal/ senk@<Windows-IP>:/path/to/backup/   # 方向也可反过来在本机推
```

**方向铁律**：Ubuntu 是开发目录，Windows 是备份。日常只"下载备份"，不"反向上传"，避免把 Ubuntu 上改好的代码冲掉。

### 13.6 编码约定速查（本项目的"肌肉记忆"）

本节是 `rules/embedded-linux.md` 在本项目中的具体化，写代码时先看这个再动手。

#### 日志约定

```
有 struct device:  dev_info / dev_err / dev_warn / dev_dbg  （probe/remove/work/read）
只有 module init/exit:  pr_info / pr_err                      （pr_fmt 前缀: "<模块名>: "）
绝不使用:  裸 printk、pr_warn（用 dev_warn 替代）
```

#### 错误处理

```
可失败调用 → 检查返回值 → 失败给具体 dev_err 或 pr_err
用户态边界:  copy_to_user / copy_from_user → 检查返回值 → 非零返回 -EFAULT
资源释放:   devm_* 优先（devm_kzalloc） → 自动释放不操心
非 devm:    goto 标签按注册顺序互逆释放（err_sysfs → err_cdev → err_class）
```

#### 并发规则（铁律）

```
timer 回调                  软中断上下文  → 禁止睡眠，禁止 mutex_lock
workqueue / read() / ioctl  进程上下文   → 可睡眠，用 mutex 保护
中断上下文 ↔ 进程上下文之间         → 用 atomic_t 传标志
不推: spinlock（本项目数据路径都在进程上下文，不需要自旋等待）
```

#### 内核版本铁律

```
当前环境: Linux 6.8.0-136-generic (Ubuntu 22.04 + HWE)
class_create:  单参数 class_create(name)            ← 不是双参数
i2c_driver.remove: 返回 void                        ← 不是 int
i2c_driver.probe:  单参数 probe(client)             ← 不是 probe(client, id)
网上教程代码都是 4.x/5.x → 先 grep 本机头文件，再移植
不确定 API: grep -rn "函数名" /lib/modules/$(uname -r)/build/include/
```

#### 注释约定

```
注释用中文，解释"为什么这样做"（不是"做了什么"——代码自己会说话）
每个函数头:  简述功能、参数、返回值、调用上下文
关键决策点:  行内注释标注 ADR 编号（如 "// ADR#2: timer only schedules work"）
分节标记:   /* ── §N: 标题 ── */
```

#### 命名约定

```
命名总原则         → 按功能命名，不用项目缩写前缀
内核模块/文件      → temp_sensor / accel_sensor / watchdog / thermal_guard
公共核心层         → sensor_core
用户态工具         → sensor_ctl（命令行测试）、collector（采集守护进程）
设备节点           → /dev/<功能名>（如 /dev/temp_sensor）
sysfs class        → "sensors" (/sys/class/sensors/)
sysfs 设备名       → 与模块名一致（temp_sensor）
导出符号           → <模块>_<功能>()（如 temp_sensor_get_milli_c()）
```

### 13.7 新模块开发 checklist（每做一个新驱动都要过一遍）

```
[ ] 在 kernel/ 下建子目录 + Makefile（目录名=功能名，如 temp_sensor/）
[ ] <功能名>.c 按 7 节结构写
[ ] §1 pr_fmt("<功能名>: ")
[ ] probe 里 dev_* 日志、devm_kzalloc、goto 清理
[ ] copy_to_user 检查返回值
[ ] 所有锁说明保护了什么对象、在哪些上下文持有
[ ] 在根 Makefile 的 KERNEL_DIRS 或 USER_DIRS 中加条目
[ ] .gitignore 确认无新构建产物遗漏
[ ] 在 verify.md 写验证步骤
[ ] make checkpatch 零 warning
[ ] make 编译通过无 warning
```

### 13.8 关键设计决策速查（从 §10 ADR 中抽出来的高频项）

| 决策 | 一句话 | 面试时怎么说 |
|---|---|---|
| timer→work 两段式 | timer 回调只 schedule_work，I2C 读在 work 里 | "软中断不能睡眠，I2C 底层持 mutex 会睡" |
| mutex 不用 spinlock | 所有数据路径都是进程上下文 | "I2C 读会睡，spinlock 持有期间不允许睡" |
| probe 用 devm_+goto | devm 自动释放，非 devm 逆序清理 | "现代内核标准写法，正点原子那套是老范式" |
| copy_to_user 查返回值 | 失败返回 -EFAULT | "不检查就返回 success = 内核泄露，安全基本功" |
| dev_* 不用 pr_* | 有 device 就用 dev_*，dmesg 里带设备名 | "能区分是哪个设备报的，多设备时救命" |
| 先写完整再抽核心层 | 先理解再抽象 | "加第二个传感器时才重构，不是一开始过度设计" |
| 虚拟 i2c_device_id 匹配 | new_device 名字必须和 id_table 完全一致 | "虚拟环境 client 没 OF 节点，走 i2c_device_id 匹配" |

---

## 14. 下一步行动（当前会话结束后执行）

1. **首次部署到 Ubuntu**（Xftp 或 scp，见 §13.5）:
   ```bash
   # Windows → Ubuntu（只传 monitor-terminal\ 代码包）
   scp -r "C:\Users\sen\Desktop\job-hunting\Linux驱动\矿用设备状态监测终端\monitor-terminal\*" \
       senk@<虚拟机IP>:~/monitor-terminal/
   # 修正换行/权限（docs 不在代码包，只处理 verify.md 和脚本）
   ssh senk@<虚拟机IP> 'cd ~/monitor-terminal && dos2unix verify.md 2>/dev/null; chmod +x scripts/*.sh'
   ```

2. **VS Code Remote-SSH 连上并打开 `~/monitor-terminal`**

3. **运行环境检查**:
   ```bash
   cd ~/monitor-terminal
   bash scripts/setup_env.sh  # 首次装包
   bash scripts/check_env.sh  # 确认全 PASS
   ```

4. **编译 Day 1 驱动**:
   ```bash
   make            # 或 make -C kernel/temp_sensor
   ```

5. **按 verify.md 执行验证**（加载→实例化→注入→读取→卸载）
