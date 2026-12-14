# EdgeSentinel 环境准备清单（无开发板 · 纯虚拟机）

> 目标：在 VMware + Ubuntu 里把跑通 EdgeSentinel 全部所需环境一次装好，阶段 0 验收通过即可开工。
> 开发形态：**VS Code Remote-SSH 直接连进 Ubuntu 编辑**，代码放在 Ubuntu 的 `~/monitor-terminal`，编译运行也在 Ubuntu；Windows 侧用 Xshell（终端）/Xftp（传输）辅助。链路配置步骤见 **`docs/WORKFLOW.md`**。
> 原则：**只装"本机编译内核模块 + 虚拟 I2C 总线"需要的东西**。正点原子课程里 80% 的环境搭建是给真实开发板用的（交叉编译、NFS、tftp、串口终端），你**一律不装**。

---

## 0. 先看这张表：课程教的 vs 你要装的

正点原子第 4 章"开发环境搭建"（p156）是为了**给开发板烧写和联调**。你的场景是**在本机 Ubuntu 上编译并加载内核模块**，两者需要的环境几乎不重叠：

| 课程内容 | 页码 | 你要不要 | 理由 |
|---|---|---|---|
| 4.1 Ubuntu 和 Windows 文件互传 | p157 | 🔸 **换方式做** | 不用课程里的 Samba 方案；日常用 VS Code Remote-SSH 直接编辑 Ubuntu，传文件用 Xftp（SFTP），详见 `docs/WORKFLOW.md` |
| 4.2 NFS 服务开启 | p163 | ❌ 不要 | NFS 是给开发板挂载根文件系统的，你没有板子 |
| 4.2.2 SSH 服务开启 | p164 | ✅ **必做** | 你的 VS Code 靠 SSH 连进 Ubuntu，这是主通道，见 WORKFLOW.md Step 3 |
| 4.3 交叉编译工具链安装 | p164 | ❌ **不要** | 这是给 ARM 板子编程序用的；你编的是**本机 x86 内核模块**，用系统自带 gcc |
| 4.4 Source Insight | p170 | ❌ 不要 | Windows 老牌代码阅读器，用 VS Code + bootlin 替代 |
| 4.5 Visual Studio Code | p186 | 🔸 **只装 Windows 侧** | Windows 装 VS Code + Remote-SSH 扩展；Ubuntu 侧不装（课程教的是 Ubuntu 桌面装） |
| 4.6 CH340 串口驱动 | p199 | ❌ 不要 | USB 转串口芯片驱动，给板子控制台用的 |
| 4.7–4.9 SecureCRT / Putty / MobaXterm | p202+ | ❌ 不要 | 串口终端工具，本机直接开终端 |
| 第 30 章 U-Boot 命令 | p696 | ❌ 不装环境 | 只看命令含义，不实际操作 |
| 第 35 章 内核顶层 Makefile | p930 | ❌ 不要 | 不重编内核（除非 i2c-stub 缺失，见 §7） |
| 第 40 章 insmod/dmesg 流程 | p1055 | ✅ **要** | 这就是你的主战场，环境必须支持 |

**结论：课程里真正要跟的只有 4.1（文件互传）和 4.5（VS Code），其余全部跳过。**

---

## 1. 宿主端（Windows 11）

| 项 | 要求 | 检查 |
|---|---|---|
| VMware Workstation | 已装（你已有） | 能启动虚拟机 |
| CPU 虚拟化 | BIOS 里 VT-x/AMD-V 已开 | VMware 不报"此主机不支持" |
| 磁盘 | 给虚拟机留 ≥ 40 GB | 内核 headers + 源码约 2–3 GB |
| 共享/传输 | Xshell（SSH 终端）+ Xftp（SFTP 传文件）；Ubuntu 侧 **openssh-server** | Xshell 能登录；Xftp 能双向传文件；VS Code Remote-SSH 能连上 |
| SSH 服务 | Ubuntu 装 `openssh-server` | Windows 上 `ssh` 能连进虚拟机 |
| VS Code | Windows 侧装 + **Remote - SSH** 扩展 | 能连上并打开 `~/monitor-terminal` |

> **阶段 0 第一件必做的事：给虚拟机打一个快照**，命名 `clean-base`。后面装崩了 30 秒回滚，比任何排错都省时间。

---

## 2. 虚拟机规格（Ubuntu）

| 项 | 推荐 | 说明 |
|---|---|---|
| 版本 | Ubuntu 20.04 / 22.04 LTS（你现有的即可） | 不建议 24.04 追新，`i2c-stub` 支持都一样，老版本教程匹配度高 |
| 内存 | ≥ 4 GB | 编内核模块不需要太多；只有自编内核才要 8 GB |
| CPU | 2 核 | 够 |
| 磁盘 | ≥ 40 GB | — |
| 网络 | NAT（默认） | 服务端 C 程序本机 127.0.0.1 访问即可，不需要桥接 |
| 用户 | 有 sudo 权限的普通用户 | 全程 `sudo` 装包/加载模块 |

验证命令：

```bash
lsb_release -a          # 看版本
uname -r                # 看内核版本，后面 headers 要对上这个
free -h                 # 内存
df -h /                 # 磁盘
```

---

## 3. 必装软件包总表（8 个）

一张表说清"为什么装、对应项目哪个部分、怎么验证"：

| # | 软件包 | 为什么需要 | 对应项目模块 | 验证命令 |
|---|---|---|---|---|
| 1 | `build-essential` | gcc/make，编 `.ko` 的基础 | 全部内核模块 | `gcc --version && make --version` |
| 2 | `linux-headers-$(uname -r)` | **最关键**：内核模块必须对着当前内核头文件编，版本错了 `insmod` 必失败 | 全部内核模块 | `ls /lib/modules/$(uname -r)/build` |
| 3 | `i2c-tools` | `i2cdetect` 扫描总线、`i2cget/i2cset` 注入传感器数据 | §4.1 虚拟传感器、调试故事 | `i2cdetect -l` |
| 4 | `linux-modules-extra-$(uname -r)` | `i2c-stub.ko` 通常在这个包（Ubuntu 通用内核） | §4.1 虚拟 I2C 总线 | `modinfo i2c-stub` |
| 5 | `kmod` | `modprobe/insmod/lsmod/modinfo` 工具集（一般已装） | 全部模块加载 | `modinfo --version` |
| 6 | `python3` | 可选：协议快速原型（服务端正式实现用 C） | §6 服务端 | `python3 --version` |
| 7 | `socat` | EXT-1 用虚拟串口对（pty）模拟传感器/PLC | EXT-1 串口帧引擎 | `socat -V` |
| 8 | `git` | 代码版本管理（可选但强烈建议） | 全部 | `git --version` |

安装命令（一条搞定，也可直接用 §5 的脚本）：

```bash
sudo apt update
sudo apt install -y build-essential linux-headers-$(uname -r) i2c-tools kmod python3 socat git
sudo apt install -y linux-modules-extra-$(uname -r)   # i2c-stub 兜底
```

### 可选（面试前不装也行）

| 包 | 用途 | 什么时候装 |
|---|---|---|
| `trace-cmd` + `linux-tools-$(uname -r)` | ftrace/perf，讲"用 ftrace 追 probe 不进来的原因"时演示 | 打磨 debug 故事时 |
| `vim` / `micro` | 虚拟机内快速改文件 | 随意 |
| `qemu-system-arm` | 无硬件跑真内核 + gdb 调试（进阶） | 阶段 4 之后想加分 |
| 内核 KASAN/lockdep | 内存/锁问题检测 | Ubuntu 通用内核默认无 KASAN，需自编内核，面试前不做 |

---

## 4. 虚拟硬件层（项目依赖的"假硬件"）

这套项目零硬件，靠内核自带模块造设备。三个层次：

### 4.1 i2c-dev（必须）——提供 `/dev/i2c-N`

```bash
sudo modprobe i2c-dev
ls /dev/i2c-*          # 应能看到若干设备节点
```

没有它，`i2c-stub` 造出的总线不会出现 `/dev/i2c-N`，用户态 `i2cdetect` 也扫不到。

### 4.2 i2c-stub（必须）——造虚拟 I2C 传感器

```bash
sudo modprobe i2c-stub chip_addr=0x48,0x53
i2cdetect -l                      # 列表里多出一条 SMBus stub adapter
i2cdetect -y <新总线号>            # 看到 48 和 53（可能显示 UU，表示已被驱动占用）
```

`0x48` = 温度传感器（temp_sensor），`0x53` = 加速度计（accel_sensor），与 DESIGN.md §4 一致。

> **寄存器注入**：`i2c-stub` 的寄存器内容可通过 `i2cset -y <bus> 0x48 0x00 <val>` 或 debugfs（`/sys/kernel/debug/i2c-stub/`）修改，这就是"让传感器动起来"的手段。

### 4.3 可选：vcan / gpio-mockup（后续扩展用）

```bash
sudo modprobe vcan                      # EXT-2/OTA 叙事、CAN 调试
sudo modprobe gpio-mockup gpio_mockup_ranges=-1,4   # 若 kernel 带该模块（Ubuntu 在 modules-extra）
```

> `gpio-mockup` 只在你将来想演"按键中断去抖"时用，本项目主线不需要，**装不上不必纠结**。

---

## 5. 一键安装 + 自检（两个脚本）

项目 `scripts/` 下已备好：

| 脚本 | 作用 | 用法 |
|---|---|---|
| `setup_env.sh` | 装包 + 加载 i2c-dev/i2c-stub + 编译加载冒烟测试 hello.ko | `bash scripts/setup_env.sh` |
| `check_env.sh` | 逐项自检，输出 PASS/WARN/FAIL 和下一步建议 | `bash scripts/check_env.sh` |

执行顺序：**先 `setup_env.sh`，再 `check_env.sh`，全 PASS 或仅剩 WARN 就算阶段 0 通过**。

---

## 6. 阶段 0 验收标准（必须满足）

| 检查项 | 通过标准 |
|---|---|
| 头文件 | `/lib/modules/$(uname -r)/build` 存在 |
| 编译 | `hello.ko` 编译成功 |
| 加载 | `insmod hello.ko` 无报错，`dmesg` 有 hello 打印，`rmmod hello` 干净 |
| 虚拟总线 | `i2cdetect -l` 有 stub adapter；`i2cdetect -y N` 看到 `48` `53` |
| 设备实例化 | `echo temp_sensor 0x48 > /sys/bus/i2c/devices/i2c-N/new_device` 不报错（驱动未就绪时会先挂上，正常） |
| 注入 | `i2cset -y N 0x48 0x00 0x2a` 成功，`i2cget -y N 0x48 0x00` 读回 `0x2a` |

六项全过，环境就绪，可以直接进阶段 1 写 `sensor_core`。

---

## 7. 需不需要重编内核？（决策树）

绝大多数情况**不需要**。只有下面这条路径才考虑：

```
modinfo i2c-stub 有输出？
├── 有 → 不需要重编内核，直接用
└── 没有
    ├── apt install linux-modules-extra-$(uname -r) 后 modinfo 有输出？
    │   ├── 有 → 搞定，不重编
    │   └── 没有 → 换发行版内核（装 generic 版）或用 QEMU 里跑自编内核
    └── 仍不行 → 面试前不折腾：改用 gpio-mockup 或纯 timer 模拟数据源（DESIGN.md 有备选）
```

自编内核（对应第 35 章 p930）只在**想开 KASAN/lockdep 或加自定义配置**时才做，属于阶段 4 之后的加分项，不是环境准备的一部分。

---

## 8. 常见坑（按出现频率排序）

| 现象 | 原因 | 解决 |
|---|---|---|
| `insmod: ERROR: could not insert module: Invalid module format` | 模块编译用的内核版本 ≠ 当前运行内核（常见于 `apt upgrade` 后没重启） | `uname -r` 与 `/lib/modules/*/build` 指向对比；重启进新内核或装对应 headers 重编 |
| `insmod: ERROR: ... Required key not available` | Secure Boot 开启，自编模块未签名 | BIOS 关 Secure Boot，或 `sudo mokutil --disable-validation` |
| `modprobe: FATAL: Module i2c-stub not found` | 没装 `linux-modules-extra-$(uname -r)` | 装该包；仍无则见 §7 |
| `i2cdetect -y N` 报 `Could not open file /dev/i2c-N` | 没加载 `i2c-dev` | `sudo modprobe i2c-dev` |
| `i2cdetect -y N` 全 `--`，看不到 48/53 | 用错了总线号，或 `i2c-stub` 没带 `chip_addr` 参数 | `i2cdetect -l` 确认 stub 那条的总线号；重载模块带参数 |
| 设备树写法在本机不生效 | 虚拟机没有真实 DT，`compatible` 匹配不触发 | 用 `i2c_device_id` + `new_device` 实例化（DESIGN.md §4.0 已决策） |
| Xftp 上传后文件属主是 root | 用了 root 会话上传 | 用普通用户会话上传；已传错则 `sudo chown -R $USER:$USER ~/monitor-terminal` |
| 上传的源码编译报换行符/权限错误 | Windows CRLF 换行或脚本无执行位 | VS Code 切 LF 或 `dos2unix`；`chmod +x scripts/*.sh` |
| `apt install linux-headers-$(uname -r)` 找不到包 | 内核是小版本 HWE 或已升级 | `apt install linux-headers-generic` 后重启 |

---

## 9. 阶段 × 环境依赖矩阵（知道什么阶段需要额外装什么）

| 阶段 | 额外需要 | 已装则跳过 |
|---|---|---|
| 0 环境 | 上表 8 个包 + i2c-dev + i2c-stub | — |
| 1 传感链路 | 无（同一套） | — |
| 2 驱动协同 | 无（misc/thermal 都是内核自带） | — |
| 3 全链路 | 无（服务端用 C，socat 已在阶段 0 装） | — |
| 4 面试打磨 | `trace-cmd`、`linux-tools-$(uname -r)`（演示 ftrace/perf） | 可选 |
| 5 EXT-1 | socat（虚拟串口对） | 已装 |
| 6 EXT-2 | `vcan` 模块、`mtdram/mtdblock`（模拟固件分区） | 已装内核模块 |
| 7 规范化 | 无（regmap/IIO 都是内核框架） | — |

---

## 10. 装完就开工：下一条命令

```bash
cd ~/monitor-terminal                  # VS Code Remote-SSH 打开的也是这个路径
bash scripts/setup_env.sh        # 装包 + 造虚拟总线 + 冒烟测试
bash scripts/check_env.sh        # 自检，看是否全 PASS
```

全 PASS 后，直接进阶段 1：`kernel/sensor_core` + `kernel/temp_sensor` 的代码。
