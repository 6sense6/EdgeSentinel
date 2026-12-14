# EdgeSentinel · 矿用设备状态监测终端

一个零硬件依赖的 Linux 嵌入式驱动项目：通过 `i2c-stub` 模拟传感器总线，实现从「内核驱动采样」到「用户态采集」再到「TCP 上报」的完整数据链路。

```
i2c-stub 虚拟传感器 → 内核驱动（采样 + 看门狗）→ 采集守护进程 → TLV 协议 → TCP 上报服务端
```

## 功能特性

- **温度传感器驱动**（`temp_sensor`）：I2C 子系统 + 字符设备框架（cdev），定时器 + workqueue 两段式采样，支持阻塞/非阻塞读、poll、sysfs 属性
- **看门狗驱动**（`edge_watchdog`）：misc 设备，标准 `WDIOC_*` ioctl，超时 `panic()` 模拟硬件复位
- **采集守护进程**（`collector`）：epoll 监听驱动事件，TLV 组帧，断线环形缓冲 + 落盘缓存，重连补传
- **上报服务端**（`server`）：TCP 字节流状态机定界，TLV 解析，CRC16 校验，CSV 落盘

## 架构

| 层 | 模块 | 技术点 |
|---|---|---|
| 硬件模拟 | i2c-stub（总线 0：0x48 温度 / 0x53 加速度） | 零硬件，模拟传感器总线 |
| 内核驱动 | `temp_sensor`、`edge_watchdog` | I2C、字符设备、定时器/workqueue、poll、sysfs、misc、ioctl、panic |
| 用户态 | `collector` | epoll、多线程、TLV 协议、环形缓冲、断线重连 |
| 服务端 | `server` | TCP、字节流状态机、CRC16、CSV |

## 当前进度

| 模块 | 状态 |
|---|---|
| `kernel/temp_sensor` | ✅ 完成（cdev + timer/work 采样 + 阻塞/非阻塞 + poll + sysfs） |
| `kernel/edge_watchdog` | ✅ 完成（misc + timer + panic） |
| `user/sensor_ctl` | ✅ 完成（命令行测试工具） |
| `user/watchdog_ctl` | ✅ 完成（看门狗测试工具） |
| `user/collector` | ✅ 完成（epoll 采集 + TLV + 断线重连） |
| `server` | ✅ 完成（TCP 收包 + TLV 解析 + CRC + CSV） |
| `kernel/thermal_guard` | 🚧 规划中（设计见 DESIGN.md §4.3） |
| `kernel/sensor_core` / `accel_sensor` | 📋 后续阶段 |

## 环境要求

- Ubuntu 22.04 虚拟机，内核 `6.8.0-136-generic`
- 依赖：`build-essential linux-headers-$(uname -r) i2c-tools kmod`
- 开发方式：VS Code Remote-SSH 编辑 Ubuntu 上的 `~/monitor-terminal`

## 快速开始

```bash
cd ~/monitor-terminal

# 1) 首次：安装依赖 + 创建虚拟 I2C 总线（重启后 i2c-stub 会消失，重跑 modprobe 即可）
bash scripts/setup_env.sh
bash scripts/check_env.sh

# 2) 编译
make                 # 编译全部；或 make -C kernel/temp_sensor

# 3) 加载驱动
sudo insmod kernel/temp_sensor/temp_sensor.ko
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
dmesg -T | tail -5

# 4) 注入温度并读取
sudo i2cset -y 0 0x48 0x00 0x2a
./user/sensor_ctl/sensor_ctl /dev/temp_sensor     # 0x2a = 42 → 4.2°C

# 5) 清理
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device
sudo rmmod temp_sensor
```

完整验证步骤（含失败排查）见 [monitor-terminal/verify.md](monitor-terminal/verify.md)。

## 目录结构

```
monitor-terminal/
  include/                    内核/用户态共享 ABI 与协议头
    temp_reading.h            struct temp_reading（采样结构体）
    tlv_proto.h               TLV 协议（帧格式 + CRC16）
  kernel/
    temp_sensor/              温度驱动
    edge_watchdog/            看门狗驱动
    thermal_guard/            过热保护（规划中）
    sensor_core/              传感核心层（规划中）
    accel_sensor/             加速度驱动（规划中）
  user/
    sensor_ctl/               传感器测试工具
    watchdog_ctl/             看门狗测试工具
    collector/                采集守护进程
  server/                     TCP 上报服务端
  scripts/                    环境搭建脚本
  verify.md                   验证步骤
docs/                         开发文档
DESIGN.md                     系统设计（架构、技术决策、演进规划）
```

## 文档

| 文档 | 内容 |
|---|---|
| [DESIGN.md](DESIGN.md) | 系统设计、分阶段路线、技术决策（ADR）、编码约定 |
| [docs/WORKFLOW.md](docs/WORKFLOW.md) | 开发链路：VS Code Remote-SSH + Xshell/Xftp |
| [docs/ENV_SETUP.md](docs/ENV_SETUP.md) | 环境准备与常见问题 |
| [docs/STUDY_MAP.md](docs/STUDY_MAP.md) | 参考教程章节对应关系 |
| [docs/DEV_LOG.md](docs/DEV_LOG.md) | 开发日志：各阶段进展、问题与经验总结 |
| [monitor-terminal/verify.md](monitor-terminal/verify.md) | 验证步骤 |

## License

GPL-2.0
