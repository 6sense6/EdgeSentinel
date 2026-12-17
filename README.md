# EdgeSentinel · 矿用设备状态监测终端

零硬件的 Linux 嵌入式驱动项目：用 `i2c-stub` 模拟传感器总线，打通「内核驱动采样 → 用户态采集守护进程 → TLV 协议 → TCP 上报服务端」的完整数据链路。

```
i2c-stub 虚拟传感器总线
        │
        ▼
内核驱动（temp_sensor / edge_watchdog）
        │  /dev/temp_sensor、sysfs
        ▼
collector 采集守护进程（epoll + 环形缓冲 + 断线重连）
        │  TLV 帧（0x55 0xAA + type + len + payload + CRC16）
        ▼
server TCP 服务端（字节流解析 + CRC 校验 + CSV 落盘）
```

## 功能模块

| 模块 | 路径 | 功能 |
|---|---|---|
| 温度传感器驱动 | `kernel/temp_sensor/` | I2C 子系统 + cdev；timer→work 两段式采样；阻塞/非阻塞读；poll；sysfs 属性 `temp`、`interval_ms` |
| 看门狗驱动 | `kernel/edge_watchdog/` | misc 设备；标准 `WDIOC_*` ioctl（读/设超时、喂狗）；单持有者约束；超时 `panic()` 模拟硬件复位 |
| 传感器测试工具 | `user/sensor_ctl/` | 命令行读 `/dev/temp_sensor`，支持阻塞、非阻塞、poll、连续读 |
| 看门狗测试工具 | `user/watchdog_ctl/` | 读取/设置超时、循环喂狗、超时 panic 演示 |
| 采集守护进程 | `user/collector/` | epoll 监听驱动事件；TLV 组帧；断线环形缓冲（256 条）+ `cache.log` 落盘；自动重连补传；心跳上报 |
| TCP 上报服务端 | `server/` | 单线程 TCP 接收；字节流状态机定界；TLV 解析；CRC16 校验；打印与 `data.csv` 落盘 |
| 共享头文件 | `include/` | `temp_reading.h`（内核/用户态共享 ABI）、`tlv_proto.h`（TLV 帧格式、CRC16、组帧/校验） |

## 环境要求

- Ubuntu 22.04（实测内核 `6.8.0-136-generic`，命令按 `$(uname -r)` 适配）
- 依赖：`build-essential linux-headers-$(uname -r) i2c-tools kmod`；6.8 内核编译需 `gcc-12`
- 无需开发板：`i2c-stub` 模拟总线 0，`0x48` 为温度传感器，`0x53` 为加速度传感器（预留）

## 快速开始

```bash
# 1) 安装依赖（首次）
sudo apt update
sudo apt install -y build-essential "linux-headers-$(uname -r)" i2c-tools kmod gcc-12

# 2) 加载虚拟 I2C 总线（重启后需重新执行）
sudo modprobe i2c-dev
sudo modprobe i2c-stub chip_addr=0x48,0x53

# 3) 编译全部（内核模块 + 用户态工具 + server）
make

# 4) 加载温度驱动并实例化设备
sudo insmod kernel/temp_sensor/temp_sensor.ko
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device 2>/dev/null || true
sudo i2cset -y 0 0x48 0x00 0x2a      # 注入 0x2a = 42 → 4.2°C
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
dmesg -T | tail -3                    # 应看到 probed at addr 0x48

# 5) 读取采样
./user/sensor_ctl/sensor_ctl /dev/temp_sensor
cat /sys/class/sensors/temp_sensor/temp          # 单位毫摄氏度：4200
cat /sys/class/sensors/temp_sensor/interval_ms   # 采样周期（默认 500）
```

### 端到端链路（collector → server）

```bash
# 终端 A：启动服务端（默认监听 0.0.0.0:8888，输出 data.csv）
cd server && ./server

# 终端 B：启动采集守护进程
cd user/collector && sudo ./collector
```

服务端将打印 `[HEARTBEAT]` 与 `[TEMP]` 帧，并持续向 `server/data.csv` 追加 `ts,milli_c` 行。杀掉服务端后 collector 继续采样并将帧写入 `cache.log`，重启服务端后自动重连、重放缓存。

### 看门狗

```bash
sudo insmod kernel/edge_watchdog/edge_watchdog.ko

./user/watchdog_ctl/watchdog_ctl -g        # 读取当前超时
./user/watchdog_ctl/watchdog_ctl -s 20     # 设置超时 20 秒
./user/watchdog_ctl/watchdog_ctl -l 5      # 循环喂狗 5 秒
./user/watchdog_ctl/watchdog_ctl -t        # 不喂狗等待超时 panic（会重启虚拟机，谨慎）
```

### 清理

```bash
pkill -f collector; pkill -f server
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device
sudo rmmod temp_sensor edge_watchdog
make clean
```

完整验证步骤与失败排查见 [verify.md](verify.md)。

## 目录结构

```
.
├── include/
│   ├── temp_reading.h          # 内核/用户态共享 ABI：struct temp_reading
│   └── tlv_proto.h             # TLV 帧格式、CRC16、组帧/校验
├── kernel/
│   ├── temp_sensor/            # 温度传感器驱动
│   ├── edge_watchdog/          # 看门狗驱动
│   ├── thermal_guard/          # 预留
│   ├── sensor_core/            # 预留
│   ├── accel_sensor/           # 预留
│   └── ext/                    # 预留
├── user/
│   ├── sensor_ctl/             # 温度传感器测试工具
│   ├── watchdog_ctl/           # 看门狗测试工具
│   └── collector/              # 采集守护进程
├── server/                     # TCP 上报服务端
├── scripts/
│   ├── setup_env.sh            # 环境安装脚本
│   ├── check_env.sh            # 环境自检脚本
│   └── mount_share.sh          # 历史备选脚本（已弃用）
├── Makefile                    # 顶层构建入口（all / kernel / user / server / clean / checkpatch）
├── verify.md                   # 验证步骤与失败排查
└── README.md
```

## 构建命令

```bash
make             # 编译全部
make kernel      # 只编译内核模块
make user        # 只编译用户态工具
make server      # 只编译服务端
make clean       # 清理构建产物
make checkpatch  # 内核代码风格检查（需内核源码中的 checkpatch.pl）
```

## License

GPL-2.0
