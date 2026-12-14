# 当前任务：Day 3 collector + server（epoll 采集 / 断线环形缓冲重连 / TLV / CSV）

> 本文件是当前任务的唯一说明，新任务开始时覆盖更新，不堆历史。
> 规则来源：rules/embedded-linux.md §2 A 类流程。

## 任务目标

在 Day 2 已跑通的 `temp_sensor.ko`（timer+work 采样 + 阻塞/非阻塞 + poll + sysfs）基础上，补上用户态完整数据链路：`collector` 采集守护进程（epoll 消费驱动的 poll 唤醒）→ TLV 组帧 → TCP 上报 → `server` 收包解析落 CSV。对应 DESIGN.md §5.1 / §6 / §7 的 L0 Day 3 切片。

## 范围（Day 3）

**做**（全部用户态，不碰内核）：
- 共享协议头 `include/tlv_proto.h`：帧格式（小端 `0x55 0xAA` + type + len(u16) + payload + CRC16）、type 枚举（0x01 HEARTBEAT / 0x02 TEMP_DATA）、payload 结构体、`crc16`（多项式 0x1021，覆盖 type+len+payload）、组帧/校验函数
- `user/collector/collector.c`（两线程）：
  - 采集线程：epoll 监听 `/dev/temp_sensor` 阻塞读（驱动的 poll 消费方）
  - 上报线程：TLV 组帧 → TCP；断线入环形缓冲（256 条）+ 落 `cache.log` → 重连后重放
  - 心跳：默认 5s 一条 HEARTBEAT（device_id + uptime_sec）
- `server/server.c`（单线程）：TCP 收包（字节流状态机找帧头）→ TLV 解析 → CRC 校验 → 打印 + 追加 `data.csv`
- 顶层 `Makefile` 接线；`verify.md` 覆盖为 Day 3 验证

**不做**（留给后续）：
- ACCEL_DATA（0x03，L2 加速度）、WDT_STATUS（0x10，L1 看门狗）、THERMAL_WARN（0x11，L1+）
- collector 喂狗线程（L1）、uevent/Netlink 监听（L1+）
- server 多客户端并发（L0 单客户端循环够用）

## 验收标准（见 verify.md）

1. make 编译通过无 warning，生成 `collector` + `server`
2. server 监听 8888，collector 连上打印 HEARTBEAT + TEMP 帧
3. server 打印 ts/milli_c 与注入值一致（4200 mC）
4. `data.csv` 持续追加 `ts,milli_c` 行
5. 杀掉 server → 重启 → collector 自动重连补传不丢（断线期间注入 3100 mC 也落盘）
6. 重连日志显示「重放 cache.log N 帧」，CRC 校验全通过

## 关联文件

| 文件 | 操作 | 作用 |
|---|---|---|
| monitor-terminal/include/tlv_proto.h | 新增 | collector/server 共享 TLV 协议（帧格式 + CRC + 组帧/校验） |
| monitor-terminal/user/collector/collector.c | 新增 | 采集守护进程（epoll + 环形缓冲 + 断线重连 + 心跳） |
| monitor-terminal/user/collector/Makefile | 新增 | 编译 collector（-pthread + -I../../include） |
| monitor-terminal/server/server.c | 新增 | TCP 收包 + TLV 解析 + CSV |
| monitor-terminal/server/Makefile | 新增 | 编译 server（-I../include） |
| monitor-terminal/Makefile | 改 | USER_DIRS 加 collector；新增 server target |
| monitor-terminal/verify.md | 改 | Day 3 验证步骤 |
| monitor-terminal/include/temp_reading.h | 不变 | Day 2 已有，collector 读采样复用 |

## 关键设计决策（面试讲点，详见 DESIGN.md §5.1/§6/§7）

- 两线程而非单线程 select：采集等内核事件、上报做网络 I/O + 定时重连，生命周期独立
- 环形缓冲扛「短抖」零延迟；cache.log 落盘扛「长断」持久不丢，两者互补
- TCP 字节流无消息边界，server 用「缓冲 + 状态机」逐字节找帧头定界，是 TLV 在流式传输下的标准做法
- CRC 覆盖 type+len+payload 不含帧头：帧头只做定界，不做完整性校验
