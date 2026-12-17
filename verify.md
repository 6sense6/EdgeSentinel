# temp_sensor Day 3 验证步骤（collector + server 端到端）

> 在 Ubuntu 虚拟机里按顺序执行。所有命令可直接复制。
> 项目路径（虚拟机内）：`~/monitor-terminal`。
> 失败先查第 7 节排查表。

## 验证结论（2026-12-14 已实跑通过 ✅）

- make 编译零 warning；server 监听 8888；collector 连上打印 HEARTBEAT(5s) + TEMP 帧
- 注入 0x2a→4200 mC、0x1f→3100 mC，ts 递增、节奏 500ms，温度换算正确
- 杀 server 断线 → 重启 → collector 自动重连 + `重放 cache.log N 帧` 补传不丢
- data.csv 完整落盘，CRC 全通过
- **调试期两个 bug 已修复并沉淀到 DESIGN.md §11.4（故事三/四）**：
  1. collector 空转把 cache.log 灌到 251 万帧 → 读后 usleep 节流 + server 帧缓冲加大
  2. `(void)truncate()` 压不掉 `warn_unused_result` → 真实处理返回值
- **空转 bug 已根治（2026-12-15）**：驱动 `.poll` 改用消费语义标志 `has_new`（work 置 1 / read 清 0），取代旧的 `milli_c >= 0` 判断。改后 epoll 水平触发不再空转，ts 严格递增、server 不再被疯狂发帧打爆。**注意：改的是驱动，重编译/重加载必须 `make -C kernel/temp_sensor` + `rmmod` 后重新 `insmod`，不能只重编 collector。**

---

## 0. 前置：Day 2 驱动已跑通

> Day 3 不碰内核，复用 Day 2 已编译的 `temp_sensor.ko`。确认驱动能正常采样：

```bash
ls ~/monitor-terminal/kernel/temp_sensor/temp_sensor.ko   # 存在
ls /dev/temp_sensor                                        # 已加载过则存在
```

---

## 1. 编译（collector + server，纯用户态）

```bash
cd ~/monitor-terminal
make                 # 一键编译 kernel + user + server
# 或只编用户态： make user server
```

期望：无 warning，生成 `user/collector/collector` 和 `server/server`。

---

## 2. 起虚拟 I2C 总线 + 加载驱动 + 注入温度

```bash
cd ~/monitor-terminal

# 起虚拟总线（重启后需重跑）
sudo modprobe i2c-dev
sudo modprobe i2c-stub chip_addr=0x48,0x53
BUS=0

# 加载驱动
sudo insmod kernel/temp_sensor/temp_sensor.ko

# 注入温度 0x2a（=42 -> 4.2°C）
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-$BUS/delete_device 2>/dev/null
sudo i2cset -y $BUS 0x48 0x00 0x2a
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-$BUS/new_device
dmesg -T | tail -3
# 期望：temp_sensor 0-0048: probed at addr 0x48 ...
```

---

## 3. 起 server

```bash
cd ~/monitor-terminal/server
./server &                          # 监听 0.0.0.0:8888，输出 data.csv
# 期望：server: 监听 0.0.0.0:8888，输出 CSV: data.csv
```

---

## 4. 起 collector

```bash
cd ~/monitor-terminal/user/collector
sudo ./collector &                  # epoll 读 /dev/temp_sensor -> TLV -> TCP
# 期望：collector: 已连接 127.0.0.1:8888
```

server 端应开始滚动打印：

```
server: 客户端 127.0.0.1:xxxxx 已连接
[HEARTBEAT] device=1 uptime=0s
[TEMP] ts=xxxxxus  temp=4200 mC (4.200 C)
...
```

---

## 5. 端到端验证（Day 3 核心验收）

### 5.1 数据流 + CSV 落盘

```bash
cd ~/monitor-terminal/server
tail -f data.csv        # 或等几秒后 cat
# 期望：持续追加 "ts,milli_c" 行，milli_c=4200
```

### 5.2 断线重连 + 缓存补传（核心）

```bash
# 1) 杀掉 server，模拟断线
pkill -f "./server"
# collector 打印：连接断开，数据将入缓冲待重放

# 2) 注入新温度 0x1f（=31 -> 3.1°C），观察 collector 仍在采集（断线期间采的数据进缓存）
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device
sudo i2cset -y 0 0x48 0x00 0x1f
echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device

# 3) 重启 server，collector 自动重连并补传断线期间的数据
cd ~/monitor-terminal/server
./server &
# 期望：collector 打印 "已连接"、"重放 cache.log N 帧"，server 端补打出断线期间的 TEMP 帧
```

**验收**：断线期间注入的温度数据（3100 mC）在重连后全部出现在 server 输出 / data.csv 中，无丢失。

### 5.3 CRC / 协议正确性（可选抽查）

```bash
# data.csv 里的 ts 逐行递增，milli_c 与注入值一致，说明 TLV 组帧+解析+CRC 全链路正确
cat data.csv
```

---

## 6. 清理

```bash
# 停 collector / server
pkill -f "./collector"
pkill -f "./server"

# 卸驱动 + 清设备
echo 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/delete_device
sudo rmmod temp_sensor

# 清理产物（可选）
cd ~/monitor-terminal && make clean
```

---

## 7. 失败排查

| 现象 | 原因 | 排查/解决 |
|---|---|---|
| `make` 报 `tlv_proto.h` 找不到 | include 路径没加对 | collector/server Makefile 的 `-I../../include` / `-I../include` 是否在；头文件是否在 `include/tlv_proto.h` |
| `make` 报 `undefined reference to pthread_*` | 没链 pthread | collector Makefile 应有 `LDLIBS += -pthread` |
| collector 连不上 server | server 没起 / 端口错 | 确认 `./server &` 已跑，`-p` 端口一致（默认 8888） |
| collector 报 `open dev: No such file` | 驱动没加载/设备没实例化 | 回第 2 节确认 `ls /dev/temp_sensor` |
| collector 报 `Permission denied` | 节点默认 root 权限 | `sudo ./collector` 或 `sudo chmod 666 /dev/temp_sensor` |
| server 打印 `CRC 校验失败` | 两端 CRC 实现不一致 / 数据错位 | 确认都 include 同一份 `tlv_proto.h`，没各写一份 CRC |
| 断线重连后没补传 | cache.log 路径/权限问题 | collector 工作目录下应有 `cache.log`；`-c` 指定的路径是否可写 |
| data.csv 为空 | server 没写到当前目录 | server 在 `server/` 下跑，csv 生成在 `server/data.csv` |
| 重连后 collector 反复"已连接/断开" | server 单客户端循环，旧连接没完全释放 | 等 1s 重试；确认 server 已重启并 listen 成功 |
| server 刷屏同一 ts → `帧缓冲溢出` → `buffer overflow` 崩溃 | 驱动 poll 缺消费语义，epoll 电平触发空转疯狂发帧 | **已根治**：驱动加 `has_new` 消费语义（work 置 1/read 清 0/poll 判 has_new）。改后必须重编驱动 + rmmod 重 insmod |
| collector 打印 `重放 cache.log N 帧` 后疯狂重连失败 | cache.log 积累了历史空转帧，重放把 server 打爆 | 删 `cache.log` 再重跑；根治仍是上面的消费语义修复 |

---

## 验收勾选（全过即 Day 3 完成）

- [ ] make 编译通过无 warning，生成 collector 和 server
- [ ] server 监听 8888，collector 连上后打印 HEARTBEAT + TEMP 帧
- [ ] server 终端打印 ts/milli_c，与注入值一致（4200 mC）
- [ ] data.csv 持续追加 `ts,milli_c` 行
- [ ] 杀掉 server 后 collector 报断线，采集不中断
- [ ] 断线期间注入新值，重启 server 后补传不丢（3100 mC 出现）
- [ ] 重连日志显示"重放 cache.log N 帧"
- [ ] CRC 校验通过，无 CRC 失败告警

---

# edge_watchdog Day 4 验证步骤（misc + timer + panic）

> 在 Ubuntu 虚拟机里按顺序执行。所有命令可直接复制。
> 模块名 edge_watchdog（避开内核自带 watchdog 框架同名冲突），节点仍是 /dev/watchdog。
> **panic 演示会重启虚拟机，务必先打快照。**

## 1. 编译

```bash
cd ~/monitor-terminal
make                 # 一键编译（含新增的 edge_watchdog 驱动 + watchdog_ctl 工具）
# 或只编 watchdog: make -C kernel/edge_watchdog && make -C user/watchdog_ctl
```

期望：无 warning，生成 `kernel/edge_watchdog/edge_watchdog.ko` 和 `user/watchdog_ctl/watchdog_ctl`。

## 2. 加载驱动 + 确认设备节点

```bash
sudo insmod kernel/edge_watchdog/edge_watchdog.ko
ls -l /dev/watchdog        # 期望存在（主设备号 10，minor 动态分配）
cat /proc/misc | grep watchdog   # 期望看到 "watchdog" 项，minor 非 130
dmesg -T | tail -3         # 期望: edge_watchdog: loaded, /dev/watchdog, timeout=15s
```

## 3. 读超时 / 设超时 / 喂狗

```bash
cd ~/monitor-terminal/user/watchdog_ctl

./watchdog_ctl -g           # 期望: 当前超时: 15 秒
./watchdog_ctl -s 20        # 期望: 设置超时 20 秒
./watchdog_ctl -g           # 期望: 当前超时: 20 秒
./watchdog_ctl              # 期望: 喂狗一次
./watchdog_ctl -l 5         # 期望: 循环喂狗 5 秒（期间不 panic）
```

## 4. 单持有者约束（open 返回 -EBUSY）

```bash
# 终端 A: 先打开 /dev/watchdog 且不关闭（用 sleep 保持持有）
exec 3<>/dev/watchdog && sleep 30   # 持有 30 秒

# 终端 B: 尝试再次打开
./watchdog_ctl -g
# 期望: open /dev/watchdog: Device or resource busy（-EBUSY）
```

## 5. panic 演示（核心，谨慎）

> ⚠️ 会触发 panic，虚拟机挂起/重启。**先打快照，关闭未保存工作。**

```bash
cd ~/monitor-terminal/user/watchdog_ctl
sudo ./watchdog_ctl -t
# 期望: 打印「设置超时 3 秒，不喂狗，等待超时 panic...」
#       约 3 秒后 dmesg 出现 panic 信息，虚拟机挂起/重启
```

重启后重新加载：`sudo insmod kernel/edge_watchdog/edge_watchdog.ko`。

## 6. 清理（正常路径，不演示 panic 时）

```bash
pkill -f watchdog_ctl 2>/dev/null
sudo rmmod edge_watchdog
```

## 失败排查

| 现象 | 原因 | 排查/解决 |
|---|---|---|
| `make` 报 watchdog 目录编译失败 | 头文件缺失 | `sudo apt install linux-headers-$(uname -r)`；确认 `kernel/edge_watchdog/edge_watchdog.c` 存在 |
| `insmod` 报 `Invalid parameters` / `module is already loaded` | 模块名与内核自带 watchdog 框架冲突 | 已用 `edge_watchdog` 避开；确认 insmod 的是 `edge_watchdog.ko` |
| 节点没创建 | misc minor 冲突 | 已用 `MISC_DYNAMIC_MINOR` 动态分配；`dmesg` 看 misc_register 报错 |
| `open /dev/watchdog: Device or resource busy` | 已有进程持有 | 正常（单持有者设计）；`pkill` 掉持有进程再试 |
| `-t` 没触发 panic | 超时没到 / timer 没跑 | 确认 `-s 3` 生效、进程没被别的喂狗打断 |
| `rmmod` 报 `Resource temporarily unavailable` | 有进程还开着 fd | 先 `pkill -f watchdog_ctl` 再 rmmod |

## 验收勾选（全过即 Day 4 完成）

- [ ] make 编译通过无 warning，生成 edge_watchdog.ko 和 watchdog_ctl
- [ ] insmod 后 /dev/watchdog 存在（主设备号 10，minor 动态分配）
- [ ] `-g` 读超时 15 秒，`-s 20` 设超时后 `-g` 读回 20 秒
- [ ] `-l 5` 循环喂狗期间不 panic
- [ ] 第二个进程 open 返回 -EBUSY（单持有者约束）
- [ ] `-t` 触发 panic（已打快照）
