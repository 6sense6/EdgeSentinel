# EdgeSentinel · 矿用设备状态监测终端

零硬件的 Linux 驱动练手项目：`i2c-stub` 模拟传感器总线 → 内核驱动采样 → 用户态采集守护进程 → TLV 协议 → TCP 上报服务端。目标是把 I2C 子系统、字符设备、定时器/workqueue、阻塞/非阻塞/poll、并发保护、sysfs、调试方法串成一条能讲透的真实数据链路。

## 当前状态

| 模块 | 状态 |
|---|---|
| kernel/temp_sensor | ✅ Day 1-2 跑通（cdev + timer/work 采样 + 阻塞/非阻塞 + poll + sysfs） |
| user/sensor_ctl | ✅ Day 1-2 测试工具完成 |
| user/collector | ✅ Day 3 跑通（epoll 采集 + TLV + 断线环形缓冲重连） |
| server | ✅ Day 3 跑通（TCP 收包 + TLV 解析 + CRC + CSV） |
| kernel/edge_watchdog | ✅ Day 4 跑通（misc + timer + panic，模块名避开内核自带 watchdog 框架） |
| kernel/thermal_guard | ⏳ L1 待开发（面试拿 DESIGN.md §4.3 讲设计即可） |
| kernel/sensor_core / accel_sensor | ⏳ L2（面试后） |

## 环境

- Ubuntu 22.04 虚拟机，内核 `6.8.0-136-generic`（`uname -r` 确认）
- 依赖：`build-essential linux-headers-$(uname -r) i2c-tools kmod`
- 开发方式：VS Code Remote-SSH 直接编辑 Ubuntu 上的 `~/monitor-terminal`；Windows 目录仅作备份（Xftp/scp）

## 快速开始（Ubuntu 虚拟机）

```bash
cd ~/monitor-terminal

# 1) 首次：装依赖 + 造虚拟 I2C 总线（重启后 i2c-stub 会消失，重跑 modprobe 即可）
bash scripts/setup_env.sh
bash scripts/check_env.sh

# 2) 编译
make                 # 编全部；或 make -C kernel/temp_sensor

# 3) 加载驱动
sudo insmod kernel/temp_sensor/temp_sensor.ko
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
dmesg -T | tail -5

# 4) 注入温度并读取
sudo i2cset -y 0 0x48 0x00 0x2a
./user/sensor_ctl/sensor_ctl /dev/temp_sensor     # raw=0x2a  temp=4.2 C

# 5) 清理
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device
sudo rmmod temp_sensor
```

完整验证步骤（含失败排查）见 [monitor-terminal/verify.md](monitor-terminal/verify.md)。

## 目录

```
monitor-terminal/            ← 可直接传 Ubuntu 的代码包（Xftp 整个拖过去即可）
  include/temp_reading.h     内核/用户态共享 ABI（struct temp_reading）
  kernel/temp_sensor/        ★ 温度驱动（Day 1 cdev；Day 2 加 timer/work/sysfs/poll）
  kernel/edge_watchdog/      看门狗驱动（Day 4 misc + timer + panic）
  kernel/{thermal_guard,sensor_core,accel_sensor}/  后续阶段（目录已预留）
  user/sensor_ctl/           命令行测试工具
  user/watchdog_ctl/         看门狗测试工具（Day 4）
  user/collector/            采集守护进程（Day 3）
  server/                    TCP 接收服务端（Day 3）
  scripts/                   setup_env.sh / check_env.sh
  verify.md                  当前任务验证步骤
docs/                        WORKFLOW / ENV_SETUP / STUDY_MAP（文档，不传 Ubuntu）
DESIGN.md                    设计蓝图（架构、ADR、面试讲稿）
```

## 文档

| 文档 | 内容 |
|---|---|
| [STARTUP_PROMPT.md](STARTUP_PROMPT.md) | 新对话启动提示词（复制即用，让 AI 快速读懂项目再开发） |
| [DESIGN.md](DESIGN.md) | 系统设计、分阶段路线、ADR、面试讲稿、§13 底层框架与编码约定 |
| [docs/WORKFLOW.md](docs/WORKFLOW.md) | 开发链路：VS Code Remote-SSH + Xshell/Xftp |
| [docs/ENV_SETUP.md](docs/ENV_SETUP.md) | 环境准备与常见坑 |
| [docs/STUDY_MAP.md](docs/STUDY_MAP.md) | 正点原子教程章节取舍 |
| [docs/DEV_LOG.md](docs/DEV_LOG.md) | 开发日志：各 Day 做了什么、踩的坑、经验（供面试环节参考） |
| [verify.md](monitor-terminal/verify.md) | 当前任务的验证步骤 |