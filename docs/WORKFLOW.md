# 开发工作流手册（VS Code Remote-SSH + Xshell/Xftp → Ubuntu 虚拟机）

> 你的实际形态：**VS Code 通过 Remote-SSH 连进 Ubuntu 直接写代码**，编译/加载/运行全部在 Ubuntu 里完成；**Xshell** 作为备用终端，**Xftp** 负责 Windows ↔ Ubuntu 的文件传输与备份。
> Ubuntu 上的工作目录（唯一开发目录）：`~/monitor-terminal`（即 `/home/<你的用户名>/monitor-terminal`）
> Windows 上的项目目录只作为**备份/归档**（Xftp 同步回来），不再直接参与编译。
> 本文档解决三件事：① 一次性把这条链路配通 ② 课程里哪些操作要做、哪些别做 ③ 每天开工的固定循环。

---

## 0. 一句话架构

```
Windows 11
  ├─ VS Code + Remote-SSH 扩展 ──SSH──┐
  ├─ Xshell（备用终端）      ──SSH──┤
  └─ Xftp（SFTP 传文件/备份）──SFTP──┤
                                      ▼
                     Ubuntu 虚拟机  ~/monitor-terminal   ← 唯一开发目录
                                      │  gcc + make + 内核 headers
                                      ▼
                .ko 内核模块 → insmod → /dev/temp_sensor → i2c-stub 虚拟传感器
```

**关键点**：
- 代码**写在 Ubuntu 上**（VS Code Remote-SSH 的文件树就是 Ubuntu 的），不是写在 Windows 再同步过去。
- Windows 上的 `C:\Users\sen\Desktop\job-hunting\Linux驱动\矿用设备状态监测终端\monitor-terminal` 是**代码备份副本**，用 Xftp 从 Ubuntu 拉回来（文档 DESIGN.md/docs/ 留在 `矿用设备状态监测终端\` 根，不传 Ubuntu）。
- 不再使用 VMware 共享文件夹（`/mnt/hgfs`）；`scripts/mount_share.sh` 仅作历史备选。

---

## 1. 一次性配置（4 步，做完就不用再管）

### Step 1 · Ubuntu 开 SSH

```bash
sudo apt update
sudo apt install -y openssh-server
sudo systemctl enable --now ssh
systemctl status ssh --no-pager | head -5
ip a | grep 'inet '        # 记下虚拟机 IP，如 192.168.x.x
```

VMware 若是 NAT 模式，Windows 一般能直连 guest IP；若连不上，用**端口转发**更稳：

> 虚拟机设置 →「网络适配器」→「高级」→「端口转发」→ 添加：主机端口 `2222`，类型 TCP，虚拟机 IP 填 `ip a` 看到的地址，虚拟机端口 `22`。

之后连接地址：`ssh -p 2222 senk@127.0.0.1`（用户名换成你的）。

### Step 2 · Xshell / Xftp 建会话

**Xshell**（终端）：

1. 新建会话 → 主机填虚拟机 IP（或 `127.0.0.1` + 端口 `2222`）→ 协议 SSH
2. 用户名/密码（或密钥）→ 连接
3. 首次登录可保存会话，以后双击即连

**Xftp**（文件传输）：

1. 新建会话 → 协议 **SFTP** → 主机/IP/端口同上
2. 连接后左侧是 Windows，右侧是 Ubuntu 家目录
3. 常用操作：
   - **上传**：把 Windows 项目目录整体拖到 Ubuntu 的 `~/monitor-terminal`（首次部署）
   - **下载/备份**：把 Ubuntu `~/monitor-terminal` 拖回 Windows 备份目录
   - 设置里可开"覆盖前提示"，避免误覆盖源码

### Step 3 · Ubuntu 建工作目录 + VS Code Remote-SSH

```bash
# Ubuntu（Xshell 里执行）
mkdir -p ~/monitor-terminal
```

Windows 侧 VS Code：

1. 扩展市场装 **Remote - SSH**（ms-vscode-remote.remote-ssh）
2. `Ctrl+Shift+P` → `Remote-SSH: Connect to Host` → `senk@192.168.x.x`（或 `-p 2222 senk@127.0.0.1`）
3. 连上后 `File → Open Folder` → `/home/senk/monitor-terminal`
4. 在 SSH 会话里装两个远程扩展：`C/C++`（跳转/补全）、`EditorConfig`
5. 之后所有编辑都在这个窗口里，保存即写入 Ubuntu，无需再传

> Windows 上**不需要**装编译器、内核头文件；这些只在 Ubuntu 里有意义。

### Step 4 · Ubuntu 装编译环境

```bash
cd ~/monitor-terminal
bash scripts/setup_env.sh      # 装依赖 + 建虚拟 I2C 总线 + hello.ko 冒烟测试
bash scripts/check_env.sh      # 自检，看是否全 PASS
```

---

## 2. 课程操作对照：具体做哪些、哪些别做

| 课程章节 | 你的具体操作 | 为什么 |
|---|---|---|
| **4.1 Ubuntu 和 Windows 文件互传**（p157） | ❌ **不按课程做 Samba**，用 **Xftp（SFTP）** 传文件；日常编辑靠 VS Code Remote-SSH，根本不传 | 你是在 Ubuntu 上直接编辑，不是"Windows 写完再传过去"；Xftp 只用于首次部署和定期备份 |
| **4.2.2 SSH 服务开启**（p164） | ✅ **必须做**，就是 §1 Step 1 | VS Code Remote-SSH 和 Xshell 都靠它 |
| **4.2.1 NFS 服务**（p163） | ❌ 不做 | NFS 给开发板挂根文件系统用，你没板子 |
| **4.3 交叉编译工具链**（p164） | ❌ **不做** | 交叉编译器是编 ARM 程序的；你编的是**本机 x86_64 内核模块**，用系统 `gcc` |
| **4.4 Source Insight**（p170） | ❌ 不做 | 用 VS Code + Remote-SSH 已足够 |
| **4.5 VS Code**（p186） | ✅ **只在 Windows 装 + Remote - SSH 扩展**，Ubuntu 侧不装 | 课程教的是 Ubuntu 桌面装 VS Code；你是远程开发形态 |
| **4.6 CH340 串口驱动**（p199） | ❌ 不做 | 给开发板串口控制台用的 |
| **4.7–4.9 SecureCRT/Putty/MobaXterm**（p202+） | ❌ 不做（你已有 Xshell，同类工具） | 你这套链路里没有串口终端需求 |
| **第 30 章 U-Boot 命令**（p696） | 📖 只读不操作 | 面试问"怎么烧系统"，能说清命令含义即可，没板子不实操 |
| **第 35 章 内核顶层 Makefile**（p930） | ❌ 不做 | 不重编内核（`i2c-stub` 用发行版现成模块，见 ENV_SETUP.md §7） |
| **第 37 章 内核移植**（p974） | ❌ 不做 | 需要真实板子 |
| **第 38 章 根文件系统**（p1010） | ❌ 不做 | 你已经在用 Ubuntu 的根文件系统 |
| **第 40 章 字符设备驱动**（p1055） | ✅ **主战场，完全照做** | insmod/dmesg/mkdev/device_create 的流程一条不落，这是项目阶段 1 的地基 |
| 第 42–63 章驱动各章 | ✅ 按 STUDY_MAP 判定执行 | 见 docs/STUDY_MAP.md |

**要下载的东西：零。** 所有依赖都是 `apt` 从软件源装，不需要去官网下载交叉编译器、内核源码、烧写工具。

---

## 3. 每天开工的固定循环

VS Code Remote-SSH 连上后，`Ctrl+\`` 打开终端就是 Ubuntu：

```bash
cd ~/monitor-terminal

# 0) 重启后第一次：虚拟总线会消失，重建（幂等）
sudo modprobe i2c-dev
sudo modprobe i2c-stub chip_addr=0x48,0x53

# 1) 编译（顶层 make 一键编全部）
make

# 2) 装载 / 重载
sudo rmmod temp_sensor 2>/dev/null
sudo insmod kernel/temp_sensor/temp_sensor.ko

# 2.5) 重启后需重新实例化设备（名字必须与 id_table 完全一致）
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device

# 3) 看日志（关键：所有 probe 失败原因都在这）
dmesg -T | tail -20

# 4) 功能验证（Day 1：注入后读原值）
sudo i2cset -y 0 0x48 0x00 0x2a
./user/sensor_ctl/sensor_ctl /dev/temp_sensor
```

**调试三板斧**（面试也讲这个）：`insmod 返回码` → `dmesg -T` → 不行就 `ftrace`/`dynamic debug`。

---

## 4. 路径约定（写代码时容易混）

| 场景 | 用的路径 |
|---|---|
| 你在 VS Code 里打开 | `/home/senk/monitor-terminal`（即 `~/monitor-terminal`） |
| Makefile 里 `M=$(CURDIR)` | 自动，不用管 |
| 驱动源码里的 `#include` | 用内核头，不涉及路径 |
| 生成的 `.ko` 在哪 | `~/monitor-terminal/kernel/temp_sensor/temp_sensor.ko` |
| `insmod` 用哪个 | `sudo insmod ~/monitor-terminal/kernel/temp_sensor/temp_sensor.ko` |
| Windows 备份副本（代码） | `C:\Users\sen\Desktop\job-hunting\Linux驱动\矿用设备状态监测终端\monitor-terminal\`（Xftp 拉回；文档在上一层 `矿用设备状态监测终端\` 根） |

> 好处：代码只在一处（Ubuntu）编辑，不存在"两份不同步"的问题；Windows 副本只用于备份和给 AI 看。

---

## 5. 这条链路的 5 个坑

| 现象 | 原因 | 解决 |
|---|---|---|
| VS Code Remote-SSH 连不上 | SSH 没启 / 防火墙 / NAT 网段不通 | `systemctl status ssh`；`sudo ufw allow 22`；改用端口转发 2222 |
| Xftp 上传后文件属主是 root | 用了 root 会话或 SFTP 提权 | 用普通用户 `senk` 的会话上传；已传错的 `sudo chown -R senk:senk ~/monitor-terminal` |
| 上传 Windows 源码后编译报"权限不足/换行符错误" | Windows CRLF 换行、或文件无执行位 | VS Code 右下角切 LF；`dos2unix`；脚本 `chmod +x scripts/*.sh` |
| Xftp 覆盖把 Ubuntu 上改的代码冲掉 | 从 Windows 反向上传了旧副本 | 记住方向：**Ubuntu 是开发目录，Windows 是备份**；覆盖前开提示；备份用"下载"不用"上传" |
| 重启后驱动加载失败、`i2c-stub` 不见了 | 模块是运行时加载的，重启即失效 | 每次开工跑 §3 第 0 步；想自动可写 systemd 服务或 rc.local |

---

## 6. 备选方案

### 6.1 纯命令行传输（不想开 Xftp 时）

Xshell 里直接 `scp`/`rsync`（同一条 SSH 通道）：

```bash
# Windows → Ubuntu（在 Windows PowerShell/cmd 里执行，或在 Xshell 里逆向操作）
scp -r "C:\Users\sen\Desktop\job-hunting\Linux驱动\矿用设备状态监测终端\monitor-terminal\*" senk@192.168.x.x:~/monitor-terminal/

# Ubuntu → Windows 备份（在 Ubuntu 终端里执行）
rsync -a --exclude='*.o' --exclude='*.ko' --exclude='*.cmd' --exclude='.*.cmd' \
    ~/monitor-terminal/ /path/to/windows/backup/
```

（端口转发时加 `-P 2222` / `-e "ssh -p 2222"`。）

### 6.2 Xftp 同步规则（推荐）

- **首次部署**：Windows → Ubuntu 全量上传（注意用 LF 换行）。
- **日常**：只在 Ubuntu 上改代码，**不反向上传**。
- **备份**：每天收工把 `~/monitor-terminal` 下载回 Windows（可排除 `*.ko *.o *.cmd`）。

---

## 7. 现在的下一步

1. 按 §1 Step 1–4 配通链路（约 15 分钟）
2. `bash scripts/check_env.sh` 全 PASS
3. 进阶段 1：`kernel/temp_sensor` 代码（已就绪，按 verify.md 验证）