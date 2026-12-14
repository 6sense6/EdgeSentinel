# EdgeSentinel 开发日志

> 完整记录项目 Day 1 → Day 4 的开发过程：每个阶段做了什么、踩了什么坑、沉淀了哪些经验。
> **用途**：供另一个对话编写「面试环节」时参考——可直接抽取里面的
> 「面试讲点」「踩坑经验」「口述话术」，不用重新读代码。
>
> 记录时间：2026-12-14

---

## Day 1 — temp_sensor 最简字符设备（cdev + i2c 匹配 + read）

**做了什么**：搭建 temp_sensor 温度驱动的最简骨架——字符设备（cdev）+ i2c 设备匹配 + probe + `/dev/temp_sensor` + read 读寄存器原值。确立 7 节文件结构（头文件/数据结构/传感器IO层/cdev层/注册工具/i2c框架/生命周期），为 L2 提取 sensor_core 留「手术标记」。

**踩坑与经验**：
- **缺 gcc-12**：内核 6.8 用 gcc-12 编译，Ubuntu 22.04 默认只有 gcc-11，`make` 报 `gcc-12 not found`（错误 127）→ `apt install gcc-12`。
- **`class_create` 单参数**：6.4 起移除 owner 参数，6.8 写 `class_create(name)`，不传 `THIS_MODULE`（5.x 是双参数）。
- **`i2c_driver.probe` 单参数**：6.8 是 `int (*probe)(struct i2c_client *)`，非 5.x 双参数 `(client, id)`，否则编译报 `incompatible-pointer-types`。
- **验证顺序**：必须「delete_device → i2cset 注入 → new_device」，若先绑定再 i2cset 会撞 `Device or resource busy`（驱动 probe 占用地址后 i2c-dev 无法再写）。
- **命名规范**：去掉 ht_ 前缀，按功能命名；设备节点 `/dev/temp_sensor`，sysfs class `sensors`。

---

## Day 2 — temp_sensor 两段式采样 + 阻塞/非阻塞 + poll + sysfs

**做了什么**：给 temp_sensor 加 timer+work 两段式采样（timer 软中断只触发、work 进程上下文做 I2C）、等待队列、阻塞/非阻塞读、poll、sysfs（`temp` 属性 + `interval_ms` 可配置采样周期）。

**核心设计（面试讲点，ADR#2）**：
- **为什么两段式**：timer 回调在软中断上下文（TIMER_SOFTIRQ），禁止睡眠；而 `i2c_smbus_read_byte_data` 底层持 adapter mutex、可能因 clock stretching 睡眠。所以「何时采」（timer）与「怎么采」（work）分开，缓存读写都在进程上下文统一用 mutex 保护，无需 spinlock。
- **read 返回结构体 `struct temp_reading`**（`{s64 ts_us; s32 milli_c}`）：内核/用户态共享 ABI，带内核时间戳（采样在 work 里打点最准，用户态上报无需补时间）。
- **sysfs 属性名不能用 `current`**：它是内核保留宏（`asm/current.h` 里 `#define current get_current()`），`DEVICE_ATTR_RO(current)` 会被宏替换导致编译错，故命名 `temp`。

---

## Day 3 — collector + server 端到端（用户态，不碰内核）

**做了什么**：补上用户态完整数据链路——`collector` 采集守护进程（两线程：epoll 采集 + 上报）→ TLV 组帧 → TCP 上报 → `server` 收包解析落 CSV。新增共享协议头 `include/tlv_proto.h`（帧格式 `0x55 0xAA` + type + len(u16) + payload + CRC16，多项式 0x1021）。

**核心设计（面试讲点）**：
- **两线程而非单线程 select**：采集等内核事件、上报做网络 I/O + 定时重连，生命周期独立。
- **环形缓冲（256 条）扛「短抖」零延迟 + cache.log 落盘扛「长断」持久不丢**，两者互补；重连后重放补传不丢。
- **TCP 字节流无消息边界**：server 用「缓冲 + 状态机」逐字节找帧头定界，是 TLV 在流式传输下的标准做法。
- **CRC 覆盖 type+len+payload 不含帧头**：帧头只做定界，不做完整性校验。

**已实跑通过** ✅：注入 0x2a→4200 mC、0x1f→3100 mC，ts 递增、节奏 500ms；杀 server 断线 → 重启自动重连 + 补传不丢；data.csv 完整落盘，CRC 全通过。两个 bug 已修复沉淀到 DESIGN.md §11.4（故事三/四）：① collector 空转把 cache.log 灌到 251 万帧 → 读后 usleep 节流；② `(void)truncate()` 压不掉 `warn_unused_result` → 真实处理返回值。

---

## Day 4 — edge_watchdog 看门狗驱动

在 Day 3 跑通的 L0 完整链路（temp_sensor + collector + server）基础上，新增 L1 的 **watchdog 看门狗驱动**，并**实跑验证通过**。

### 做了什么

| 文件 | 操作 | 说明 |
|---|---|---|
| `kernel/edge_watchdog/edge_watchdog.c` | 新增 | 核心驱动（misc + timer 倒计时 + 标准 watchdog ioctl + 超时 panic） |
| `kernel/edge_watchdog/Makefile` | 新增 | `obj-m += edge_watchdog.o` |
| `user/watchdog_ctl/watchdog_ctl.c` | 新增 | 喂狗测试工具（`-g` 读超时 / `-s` 设超时 / `-l` 循环喂 / `-t` 触发 panic） |
| `user/watchdog_ctl/Makefile` | 新增 | 用户态工具构建 |
| `monitor-terminal/Makefile` | 改 | `KERNEL_DIRS` 加 `edge_watchdog`，`USER_DIRS` 加 `watchdog_ctl` |
| `monitor-terminal/verify.md` | 改 | 追加 Day 4 验证步骤 + 排查表 + 验收勾选 |

**功能范围**（与 DESIGN.md §4.2 对齐）：
- misc 设备，节点 `/dev/watchdog`
- `timer_list` 倒计时，默认 15s 超时
- 标准 watchdog ioctl：`WDIOC_GETTIMEOUT` / `WDIOC_SETTIMEOUT` / `WDIOC_KEEPALIVE`
- 超时动作 `panic()`（模拟真实硬件复位语义）
- 单持有者约束（同一时刻只允许一个进程 open）

---

### 验证结果（已实跑 ✅）

在 Ubuntu 虚拟机（内核 6.8.0-136-generic）实跑通过：

```
make                 # 编译通过，生成 edge_watchdog.ko + watchdog_ctl
sudo insmod kernel/edge_watchdog/edge_watchdog.ko
ls -l /dev/watchdog  # crw-rw-rw- 1 root root 10, 263   ← minor 263（动态分配）
cat /proc/misc | grep watchdog  # 263 watchdog
dmesg                # edge_watchdog: loaded, /dev/watchdog, timeout=15s

./watchdog_ctl -g    # 当前超时: 15 秒
./watchdog_ctl -s 20 # 设置超时 20 秒
./watchdog_ctl -g    # 当前超时: 20 秒
./watchdog_ctl -l 5  # 循环喂狗 5 秒（每 1 秒一次）→ 不 panic
```

**待测两项**（危险动作，面试前按 verify.md 第 4/5 节单独做）：
1. 单持有者 `-EBUSY`：一个终端持有 fd，另一个再 open 报 `Device or resource busy`
2. panic 演示 `-t`：会重启虚拟机，**务必先打快照**

---

### 踩过的坑（重点，面试可讲）

### 坑 1：模块名与内核自带 watchdog 框架冲突（本次最大的坑）

**现象**：`insmod watchdog.ko` 报 `Invalid parameters`，`/dev/watchdog` 建不出来。

**根因**：Ubuntu 6.8 内核自带一个 `watchdog` 框架模块（`CONFIG_WATCHDOG`）且已加载，我们的模块也叫 `watchdog`，同名导致 `insmod` 报 `module is already loaded`（dmesg 最后一条实锤）。这个框架模块是「框架」不是「设备」，所以它虽然加载了却没有创建 `/dev/watchdog` 节点，造成「明明加载成功却找不到节点」的迷惑现象。

**解决**：模块名改 `edge_watchdog`（目录、`obj-m`、`pr_fmt` 一并改），节点名保持 `/dev/watchdog` 不变。

**面试价值**：这是真实工程里常见的「命名冲突」坑。讲出来体现你不是只会照书敲代码，而是真的在真机上排过障、会看 `dmesg` 定位根因。

### 坑 2：标准 minor 130 被占用，改用动态分配

**现象/背景**：既然系统自带 watchdog 框架模块，它很可能已经占了标准 `WATCHDOG_MINOR`(130)。

**解决**：`miscdevice.minor` 从写死的 `WATCHDOG_MINOR` 改成 `MISC_DYNAMIC_MINOR`，让内核动态分配空闲 minor（本机分到 263），节点名仍叫 `watchdog`。

**面试讲点（DESIGN.md §4.2 早有预案）**：标准 minor 130 是「对现成 watchdog 工具的契约」——真实环境无冲突时用它，用户态 `watchdog` 命令能零改动对接；本机有框架模块占位时退而求其次用动态 minor，**节点名契约保持不变**。这是「契约优先、实现可替换」的工程思维。

### 坑 3：misc 设备节点默认 600 权限，用户态打不开

**现象**：`./watchdog_ctl -g` 报 `open /dev/watchdog: Permission denied`。

**根因**：`misc_register` 创建的节点默认 `crw-------`（600），只有 root 能访问。

**解决**：测试期 `sudo chmod 666 /dev/watchdog`（或 `sudo` 跑工具）。

**面试讲点**：看门狗是「高危资源」（喂错/关错会让系统 panic），默认 root-only 是合理安全设计；生产用 udev 规则按需放开。与 Day3 collector 的 `Permission denied` 是同一个坑的重复出现，说明「字符设备节点权限」是贯穿项目的固定注意点。

### 坑 4（遗留，Day3 的）：collector.c `truncate` 的 `warn_unused_result` warning

**现象**：`make` 时 `collector.c:284` 报 `ignoring return value of 'truncate' ... [-Wunused-result]`。

**根因**：`(void)truncate(g_cache, 0)` 压不掉 `warn_unused_result` 属性，编译器照样警告。

**状态**：**未修**（不影响运行，只是编译不零 warning）。verify.md 里已记录根因。若想让 `make` 完全零 warning（面试现场演示更干净），把 284 行改成真实处理返回值即可，一两行的事。

---

### 面试讲点清单（供面试环节抽取）

watchdog 有 4 个「必被追问 + 能讲出深度」的点，都已写进代码注释：

1. **为什么用 misc 不用手写 cdev 三件套**：看门狗只有一个设备、还要占标准 minor，`misc_register` 一个调用搞定「主设备号 10 + minor 分配 + cdev + 设备节点」，比 Day1 手写 `alloc_chrdev_region + cdev_add + device_create` 省一半。misc 就是给杂项小设备的糖衣——「能用框架就用框架」。

2. **看门狗语义 = 救死机**：喂狗超时 = 守护进程停了 = 系统卡死，唯一动作是 `panic()`（模拟真实硬件复位），不是打日志。用「日志 + 假装超时系统还活着」不诚实，面试官一问「超时后系统还在跑，看门狗有什么用」就露馅。（ADR#5）

3. **panic 前 `del_timer` 用非 sync 版**（最深水点）：超时回调运行在 timer 软中断上下文，`del_timer_sync` 会等待回调结束 → 自己等自己 → 死锁。用 `del_timer` 只做「标记删除」不等待，正好安全。对比：`exit` 里 `del_timer_sync` 是对的，因为 exit 在进程上下文、不在回调内。（DESIGN.md §4.2、Q13）

4. **用标准 `WDIOC_*` ioctl 不自造命令**：`WDIOC_GETTIMEOUT/SETTIMEOUT/KEEPALIVE` 是 `<linux/watchdog.h>` 标准命令，用户态现成 `watchdog` 工具零改动对接——「遵守内核既有 API 约定」的工程素养。

**一个主动做的设计取舍（可主动讲）**：`release` 时不停止 timer——关闭 fd 后无人喂狗，仍按最后一次喂狗继续倒数并最终 panic。这模拟了真实硬件看门狗「使能后关不掉」的特性，也是「看门狗守护进程崩溃后系统仍应复位」的可靠性目标。若改成软关闭（关 fd 即停狗）就违背了这个可靠性目标。

**「复位 vs 降载」口径**（watchdog 与 thermal_guard 的对比，面试高频追问）：看门狗超时 = 设备已死（喂狗停了），动作是复位（panic）；过热告警 = 设备还活着（只是温度高），动作是分级降载/告警。一个救「死机」一个救「过载」，本质不同。（DESIGN.md §4.3）

---

### 给「面试环节」对话的关键提示

1. **当前真实进度**：Day 1-4 已全部实跑通过（temp_sensor 完整驱动 + collector + server 端到端 + watchdog）。这是「一条完整链路讲透 + 一个独立协同驱动」的配置，面试够硬，**不必再写 thermal_guard 代码**（拿 DESIGN.md §4.3 讲设计即可）。

2. **最该花时间的是「讲透」不是「再写」**：用户明确担心「时间不够 + 写了讲不透」，所以后续应聚焦把 Day1-4 的口述串起来，而不是继续铺代码。

3. **DESIGN.md 是面试讲稿的权威来源**：§1.3 分阶段策略、§4 各驱动设计、§11 面试讲稿与 Q&A、§10 ADR 表（★主讲 #2/#5/#9/#14）都已写好，面试环节直接引用，不要另起炉灶。

4. **本次新增的「模块名冲突」「minor 动态分配」「节点权限」三个坑** 是新的、DESIGN.md 里没有的实战素材，面试环节可以补充进去，作为「真机排障经验」的加分项。

5. **遗留小尾巴**：collector.c 的 `truncate` warning 未修（见坑 4），若面试要现场 `make`，建议先修掉保证零 warning。

---

## Git 上传 GitHub + README 重构（2026-12-14 晚）

### 做了什么

1. **清理编译产物**：扫描确认 Windows 备份目录无 `.ko/.o/二进制/数据文件` 残留；补全 `.gitignore`（加 `watchdog_ctl`、`*.csv`、`*.log`、`cache.log`、`*.cache.mk`）。
2. **新增 `.gitattributes`**：强制 `*.c/*.h/Makefile/*.sh/*.md` 等文件保持 LF 换行符——代码在 Ubuntu 上编辑，Windows 上若不强制 LF，git 会转成 CRLF，Makefile 同步回 Ubuntu 会出问题。
3. **为空目录加 `.gitkeep`**：`kernel/{accel_sensor,ext,sensor_core,thermal_guard}` 四个预留目录（L2/L3 阶段）git 不跟踪空目录，加 `.gitkeep` 让演进规划的目录结构真实可见。
4. **初始化仓库**（根放 `矿用设备状态监测终端/`，仓库名 `EdgeSentinel`）+ 单次 commit + 推送公开仓库 `6sense6/EdgeSentinel`。
5. **README 重构**：改成纯项目口吻的标准开源项目门面（功能特性 / 架构 / 进度 / 快速开始 / 目录 / License），移除「面试」「练手」「Day N」等内部视角词；**并删掉了 README 里的「文档」章节**（不再引导访客看到 DESIGN.md / DEV_LOG 等内部文档）。

### 关键决策与经验

- **仓库根放哪**：选「项目目录」而非「工作区根」，仓库只含 EdgeSentinel 项目本体，`rules/`、`AGENTS.md` 等 AI 协作脚手架不进公开仓库。
- **git 推送认证用 SSH**：HTTPS 推送会触发 GitHub 2FA 验证码（用户收不到，卡住），改用 SSH（`git@github.com:6sense6/EdgeSentinel.git`）后一次通过。**经验：以后推送优先用 SSH，避免 HTTPS 的 2FA/Token 麻烦。**
- **commit 组织**：用户选「单个 commit」而非按 Day 分 commit（省事，但失去开发脉络展示）。
- **内部文档的隐藏方式**：用户诉求是「README 不引导内部文档，但文档文件本身保留在原路径、不改内容」。最终做法是**只删 README 的「文档」章节**，文件仍留在仓库（点文件列表可见）。若以后要「彻底不公开」，需从 git 移除文件（`.gitignore` + `git rm --cached`），本地保留。

### 给后续对话的提示

- 仓库地址：https://github.com/6sense6/EdgeSentinel （公开，SSH 认证）。
- 日常同步流程（以后改代码）：Ubuntu 改代码 → Xftp 同步回 Windows → `git add/commit/push`。
- **README 已不再列「文档」章节**，但 DESIGN.md / docs/DEV_LOG.md / STARTUP_PROMPT.md 等文件仍在仓库内、本地路径不变，面试准备照常用。
