# EdgeSentinel 新对话启动提示词

> 每次开新对话推进项目开发时，复制下方【完整版】、填上本次任务、贴到第一条消息。
> 项目：矿用设备状态监测终端（EdgeSentinel）· 零硬件 Linux 驱动练手项目
> 工作区根目录：`C:\Users\sen\Desktop\job-hunting\Linux驱动`

---

## 一、怎么用（3 步）

1. 复制下方「完整版提示词」整段
2. 末尾填上本次具体任务（例如"Day2: temp_sensor 加 timer+work 两段式采样"）
3. 贴到新对话第一条消息

AI 收到后会：按顺序读文件 → 用 3-5 句话复述理解 → 给 3-8 行方案 + 文件列表 → **等你确认** → 再动代码。

---

## 二、文件加载链路（AI 按此顺序读）

| 顺序 | 文件（相对工作区根） | 目的 | 必读？ |
|---|---|---|---|
| ①规则 | `rules/embedded-linux.md` | 教 AI 怎么干：A/B 类流程、环境事实、代码规范 | 每次必读 |
| ②任务 | `矿用设备状态监测终端/project_doc/request.md` | 现在干什么：目标、范围、验收标准 | 每次必读 |
| ③蓝图 | `矿用设备状态监测终端/DESIGN.md`（只读相关节） | 为什么这么设计：架构、ADR、编码约定 | 按任务选节 |
| ④代码 | `矿用设备状态监测终端/monitor-terminal/` 下已有 .c/.h | 已有什么：7 节结构、共享 ABI、当前实现 | 写代码时读 |
| ⑤验证 | `矿用设备状态监测终端/monitor-terminal/verify.md` | 怎么验收：编译加载步骤、期望输出、失败排查 | 收尾时读 |

**DESIGN.md 按任务选节**（不读全文 1000+ 行）：

| 任务 | 读 DESIGN.md 哪几节 |
|---|---|
| 写 temp_sensor（Day2 及以后） | §4.1 内核设计 + §13 编码约定 |
| 写 collector / server | §5 用户态 + §6 服务端 + §7 TLV 协议 |
| 写 watchdog / thermal_guard | §4.2 + §4.3 |
| 整理面试笔记 | §9 ADR + §11 面试讲稿 |

---

## 三、完整版提示词（复制这段）

```
我是 EdgeSentinel（矿用设备状态监测终端）项目的开发者，正在推进 Linux 驱动开发。

工作区根目录：C:\Users\sen\Desktop\job-hunting\Linux驱动
- 项目文档在：矿用设备状态监测终端\（DESIGN.md / README.md / docs/ / project_doc/）
- 代码包在：矿用设备状态监测终端\monitor-terminal\（可直接传 Ubuntu ~/monitor-terminal）
- 环境事实：Ubuntu 22.04 虚拟机，内核 6.8.0-136-generic，i2c-stub 模拟传感器
  （0x48=温度 / 0x53=加速度，总线号 0），零硬件，Windows 目录只是备份不能编译。

请按以下顺序读取文件，建立上下文后再和我讨论任务：

【①规则】rules/embedded-linux.md（工作区唯一规则源）
  重点理解：A类(写代码)/B类(面试笔记)两套流程、环境事实（内核6.8、i2c-stub总线号0、
  零硬件）、代码规范（devm_* 优先、goto 逆序清理、copy_to_user 检查返回值、
  dev_* 日志不用裸 printk、不确定的 API 先 grep 头文件不凭记忆写）。
  注：WorkBuddy/Claude Code/Codex 会自动读 AGENTS.md/CLAUDE.md 并 @ 导入此规则，
  若已加载可跳过本步。

【②当前任务】矿用设备状态监测终端/project_doc/request.md
  告诉你现在要做什么、范围（做什么和不做什么）、验收标准。

【③架构蓝图】矿用设备状态监测终端/DESIGN.md —— 只读下面三节：
  §1 项目定位、§3 架构与目录、§13 底层框架与编码约定。
  不要通读全文（1000+行），其他节按需查。

【④已有代码】矿用设备状态监测终端/monitor-terminal/ 下：
  kernel/temp_sensor/temp_sensor.c（看文件头注释的7节结构，理解Day1已实现什么、
    Day2要在哪节追加字段和代码）
  include/temp_reading.h（内核/用户态共享 ABI：struct temp_reading）
  user/sensor_ctl/sensor_ctl.c（用户态测试工具）

【⑤验证】矿用设备状态监测终端/monitor-terminal/verify.md
  编译加载步骤、期望输出、失败排查表。

读完后请：
1. 用3-5句话复述你对项目的理解（架构分层、当前进度、关键约束）
2. 确认你理解 A 类流程：先给3-8行方案 + 将要新增/修改的文件列表，我确认后再动代码
3. 然后等我给出本次具体任务

—— 本次我要推进的任务是：【在这里写，例如：Day2 给 temp_sensor 加 timer+work 两段式采样 + 等待队列 + poll + sysfs】
```

---

## 四、极简版（快速问答 / 查个东西时用）

```
这是 EdgeSentinel Linux 驱动项目（工作区根：C:\Users\sen\Desktop\job-hunting\Linux驱动）。
规则源是 rules/embedded-linux.md，蓝图是 矿用设备状态监测终端/DESIGN.md，
代码在 矿用设备状态监测终端/monitor-terminal/。
请先读 rules/embedded-linux.md 和 矿用设备状态监测终端/project_doc/request.md，
然后帮我：【写你的问题/任务】
```

---

## 五、三条铁律（AI 必须遵守，违反就纠正它）

1. **先给方案再动手**——规则 §2 第 2 条要求：有歧义先问，确认后再改代码。如果 AI 读完文件直接开始写代码，叫它停下来先给方案。

2. **DESIGN.md 按节读，不读全文**——全文 1000+ 行，通读会信息过载。按上方「按任务选节」表只读相关节。

3. **不编造编译/加载输出**——规则最硬的一条：「未确认能连到虚拟机时，不得声称已编译/已加载/已验证」。Windows 目录是备份副本不能编译。如果 AI 说"已验证通过"，追问它是在 Ubuntu 虚拟机里真实跑的，还是编的。真实输出应该有具体的 dmesg / i2cdetect / sensor_ctl 打印。

---

## 六、不同 AI 工具的规则加载差异

| 工具 | 自动读什么 | 提示词里还要让它读 |
|---|---|---|
| WorkBuddy / Claude Code / Codex | AGENTS.md / CLAUDE.md → 自动 @ 导入 rules | request.md、DESIGN.md 选节、代码、verify.md |
| Cursor / Trae / Copilot | 不自动读 | 五层全部要在提示词里列明 |

所以对前一类工具，提示词第①步可简化为"确认规则已加载"；对后一类，五层都要明列。

---

## 七、日常推进的典型任务示例

填在提示词末尾的任务，参考这些写法。按项目阶段分了类，直接复制对应的那一条，替换提示词末尾【在这里写……】即可。

### 7.1 主线冲刺（Day 1-5，面试前 L0 最小闭环）

| 阶段 | 任务原文（复制即用） | 说明 |
|---|---|---|
| Day 1 | `Day1：写 temp_sensor 最简 cdev（i2c 匹配 + read 直读寄存器），产出 verify.md` | 已✅（2026-12-14 完成并验证） |
| Day 2 | `Day2：给 temp_sensor 加 timer+work 两段式采样 + 等待队列 + 阻塞/非阻塞读 + poll + sysfs` | 已✅（完成并验证） |
| Day 3 | `Day3：写 collector（epoll 采集 + 断线环形缓冲重连）和 server（TCP 收包 + TLV 解析 + CSV）` | 已✅（完成并验证，断线补传通过） |
| Day 4 | `Day4：打磨 debug 故事 + 写 3 分钟讲稿 + 白板架构图` | debug 故事见 DESIGN.md §11.4（已有 4 个） |
| Day 5 | `Day5：模拟面试，按 §11 讲稿逐条问答，帮我挑卡壳的点` | 可让 AI 扮演面试官追问 |

### 7.2 验证 / 排障类（最常见，每次改完代码都要）

| 场景 | 任务原文 |
|---|---|
| 走验证流程 | `我在虚拟机执行 verify.md，把真实输出贴给你，帮我确认是否符合预期` |
| 编译/加载报错 | `编译报错：[贴报错]，帮我定位是 6.8 API 差异还是代码问题` |
| 现象不对 | `[现象]，dmesg 输出是：[贴日志]，帮我分层定位` |
| 传代码到虚拟机 | `帮我把 monitor-terminal/ 传 Ubuntu 的命令整理出来（scp + dos2unix + 权限）` |

### 7.3 内核驱动扩展（L1-L3，面试后 / 时间充裕）

| 阶段 | 任务原文 |
|---|---|
| L1 watchdog | `L1：写 watchdog 驱动（misc_register + timer + panic 超时语义），先给方案` |
| L1 thermal_guard | `L1：写 thermal_guard 过热保护（轮询 temp_sensor 导出符号 + 阈值 sysfs + dev_crit）` |
| L2 抽 sensor_core | `L2：把 temp_sensor 的第 3/4/5 节抽成 sensor_core，再填 accel_sensor 的 ops` |
| L3 uart_frame | `L3：写 uart_frame 串口帧引擎（RX 中断上半部 + workqueue 下半部 + 帧头 0xAA 同步）` |

### 7.4 面试笔记类（B 类，不走编译流程）

| 场景 | 任务原文 |
|---|---|
| ADR 口述稿 | `整理面试笔记：DESIGN.md §9 的 ADR ★主讲 4 条，帮我写成能直接口述的稿子` |
| 3 分钟讲稿 | `整理面试笔记：按 §2.3 数据流主线，写一版 3 分钟讲稿（每环一句话原理）` |
| 高频追问 | `整理面试笔记：§11.3 的高频追问，每条给我"标准答案 + 一个坑"` |
| 架构图口述 | `整理面试笔记：帮我用文字描述白板架构图怎么画（L0 五层 + 数据流向）` |

### 7.5 任务写法要点（照着这个格式，AI 不用追问）

写任务时尽量包含这几项，AI 就能直接开工、少返工：

1. **明确 Day/阶段**——对齐 DESIGN.md §9 落地路径，AI 知道当前进度到哪
2. **说清做什么 + 不做什么**——例如"加 timer+work 采样，不加 EXPORT_SYMBOL（留 Day3）"
3. **点出关联文件**——不确定 AI 会自己读 request.md，但显式写更稳
4. **验收标准**——"checkpatch 零 warning + 虚拟机 insmod 干净"之类

> 完整版任务说明应该写进 `project_doc/request.md`（A 类流程要求），提示词末尾只写一句话摘要即可，AI 会去读 request.md 拿细节。
