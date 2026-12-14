#!/usr/bin/env bash
# EdgeSentinel 环境一键安装脚本（Ubuntu 虚拟机 / 无开发板）
# 用法: bash scripts/setup_env.sh
# 做的事: 装依赖包 -> 加载 i2c-dev/i2c-stub -> 编译加载冒烟测试 hello.ko
set -uo pipefail

GREEN=$'\033[1;32m'; YELLOW=$'\033[1;33m'; RED=$'\033[1;31m'; BLUE=$'\033[1;34m'; NC=$'\033[0m'
ok()   { printf '%s[ OK ]%s %s\n' "$GREEN" "$NC" "$*"; }
warn() { printf '%s[WARN]%s %s\n' "$YELLOW" "$NC" "$*"; }
die()  { printf '%s[FAIL]%s %s\n' "$RED" "$NC" "$*"; exit 1; }
step() { printf '\n%s==> %s%s\n' "$BLUE" "$*" "$NC"; }

KREL="$(uname -r)"
SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"

step "0. 环境信息"
printf '  内核: %s\n  发行版: %s\n  用户: %s\n' "$KREL" "$(. /etc/os-release 2>/dev/null && echo "$PRETTY_NAME" || echo unknown)" "$(id -un)"

step "1. 安装基础软件包"
$SUDO apt update -qq || warn "apt update 失败，继续尝试安装"
PKGS="build-essential i2c-tools kmod python3 socat git"
$SUDO apt install -y $PKGS || die "基础包安装失败，请检查网络或软件源"

step "2. 安装与当前内核匹配的头文件"
if $SUDO apt install -y "linux-headers-$KREL"; then
    ok "linux-headers-$KREL 已安装"
else
    warn "linux-headers-$KREL 不存在，尝试 linux-headers-generic（装完需重启进对应内核）"
    $SUDO apt install -y linux-headers-generic || die "头文件安装失败（见 docs/ENV_SETUP.md §8）"
fi
if [ ! -e "/lib/modules/$KREL/build" ]; then
    die "/lib/modules/$KREL/build 不存在：当前内核与已装头文件版本不一致，请重启后重跑本脚本"
fi
ok "内核构建目录存在: /lib/modules/$KREL/build"

step "3. 确保 i2c-stub 模块可用"
if ! modinfo i2c-stub >/dev/null 2>&1; then
    warn "未找到 i2c-stub，尝试安装 linux-modules-extra"
    $SUDO apt install -y "linux-modules-extra-$KREL" || warn "linux-modules-extra-$KREL 安装失败"
    modinfo i2c-stub >/dev/null 2>&1 || die "i2c-stub 仍不可用，见 docs/ENV_SETUP.md §7 决策树"
fi
ok "i2c-stub 可用: $(modinfo -F filename i2c-stub 2>/dev/null)"

step "4. 加载 i2c-dev 与 i2c-stub（0x48 温度 / 0x53 加速度）"
$SUDO modprobe i2c-dev || die "i2c-dev 加载失败"
$SUDO modprobe i2c-stub chip_addr=0x48,0x53 || die "i2c-stub 加载失败"
ok "i2c-dev / i2c-stub 已加载"

step "5. 定位虚拟总线并扫描"
BUS=""
for f in /sys/bus/i2c/devices/i2c-*/name; do
    if grep -qi 'stub' "$f" 2>/dev/null; then
        BUS="$(basename "$(dirname "$f")" | sed 's/i2c-//')"
        break
    fi
done
if [ -z "$BUS" ]; then
    warn "没找到 stub adapter，手动执行 i2cdetect -l 查看"
else
    ok "虚拟总线号: i2c-$BUS"
    printf '  i2cdetect -y %s 结果:\n' "$BUS"
    i2cdetect -y "$BUS" 2>/dev/null | sed 's/^/    /' || warn "i2cdetect 执行失败（是否已 modprobe i2c-dev？）"
fi

step "6. 冒烟测试：编译并加载 hello.ko"
TMPD="$(mktemp -d /tmp/smoke_test.XXXXXX)"
cat > "$TMPD/hello.c" <<'CEOF'
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>

static int __init hello_init(void)
{
    pr_info("smoke_test: module loaded, kernel %d.%d\n", LINUX_VERSION_CODE >> 16, (LINUX_VERSION_CODE >> 8) & 0xff);
    return 0;
}
static void __exit hello_exit(void)
{
    pr_info("smoke_test: module unloaded\n");
}
module_init(hello_init);
module_exit(hello_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("EdgeSentinel");
MODULE_DESCRIPTION("smoke test for kernel module toolchain");
CEOF
cat > "$TMPD/Makefile" <<'MEOF'
obj-m += hello.o
KDIR := /lib/modules/$(shell uname -r)/build
all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules
clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
MEOF

if make -C "$TMPD" >/tmp/smoke_test_build.log 2>&1; then
    ok "hello.ko 编译成功"
else
    printf '%s[FAIL]%s 编译失败，日志尾:\n' "$RED" "$NC"
    tail -n 20 /tmp/smoke_test_build.log | sed 's/^/    /'
    die "编译链有问题，检查 headers 与 gcc"
fi

if $SUDO insmod "$TMPD/hello.ko" 2>/tmp/smoke_test_insmod.err; then
    ok "insmod 成功"
    dmesg | grep -i 'smoke_test' | tail -n 2 | sed 's/^/    /'
    $SUDO rmmod hello && ok "rmmod 成功"
else
    printf '%s[FAIL]%s insmod 失败:\n' "$RED" "$NC"
    sed 's/^/    /' /tmp/smoke_test_insmod.err
    if grep -qi 'key\|signature' /tmp/smoke_test_insmod.err; then
        warn "疑似 Secure Boot 拦截自编模块：BIOS 关闭 Secure Boot，或 sudo mokutil --disable-validation"
    fi
fi
rm -rf "$TMPD"

step "完成"
cat <<EOF
下一步:
  1) bash scripts/check_env.sh        # 逐项自检
  2) 进入阶段 1：编写 kernel/sensor_core + kernel/temp_sensor
提示:
  - 虚拟总线号如为 i2c-$BUS，实例化设备用:
      echo temp_sensor  0x48 | sudo tee /sys/bus/i2c/devices/i2c-$BUS/new_device
      echo accel_sensor 0x53 | sudo tee /sys/bus/i2c/devices/i2c-$BUS/new_device
  - 重启后 i2c-stub 会消失，重跑本脚本或手动 modprobe 即可
EOF
