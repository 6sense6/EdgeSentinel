#!/usr/bin/env bash
# EdgeSentinel 环境自检脚本（只读检查，不改系统）
# 用法: bash scripts/check_env.sh
# 输出: 每项 PASS / WARN / FAIL + 汇总 + 下一步建议
set -uo pipefail

GREEN=$'\033[1;32m'; YELLOW=$'\033[1;33m'; RED=$'\033[1;31m'; BLUE=$'\033[1;34m'; NC=$'\033[0m'
PASS=0; WARN=0; FAIL=0

p() { PASS=$((PASS+1)); printf '%s[PASS]%s %-34s %s\n' "$GREEN" "$NC" "$1" "${2:-}"; }
w() { WARN=$((WARN+1)); printf '%s[WARN]%s %-34s %s\n' "$YELLOW" "$NC" "$1" "${2:-}"; }
f() { FAIL=$((FAIL+1)); printf '%s[FAIL]%s %-34s %s\n' "$RED" "$NC" "$1" "${2:-}"; }
h() { printf '\n%s--- %s ---%s\n' "$BLUE" "$1" "$NC"; }

KREL="$(uname -r)"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$HERE")"

h "系统"
printf '  内核 %s | %s | %s\n' "$KREL" "$( (. /etc/os-release 2>/dev/null && echo "$PRETTY_NAME") || echo unknown )" "$(uname -m)"

h "编译链"
command -v gcc  >/dev/null && p "gcc"  "$(gcc -dumpversion)" || f "gcc" "未安装: sudo apt install build-essential"
command -v make >/dev/null && p "make" "$(make -v | head -1 | awk '{print $3}')" || f "make" "未安装: sudo apt install build-essential"
if [ -e "/lib/modules/$KREL/build/Makefile" ]; then
    p "内核头文件 build 目录" "/lib/modules/$KREL/build"
elif [ -e "/lib/modules/$KREL/build" ]; then
    p "内核头文件 build 目录" "存在"
else
    f "内核头文件 build 目录" "缺失: sudo apt install linux-headers-$KREL"
fi

h "模块工具与加载状态"
command -v insmod   >/dev/null && p "insmod/rmmod/lsmod" "可用" || f "kmod 工具" "sudo apt install kmod"
modinfo i2c-stub >/dev/null 2>&1 && p "i2c-stub 模块存在" "$(modinfo -F filename i2c-stub)" || f "i2c-stub 模块存在" "缺: sudo apt install linux-modules-extra-$KREL"
lsmod | grep -q '^i2c_dev'  && p "i2c-dev 已加载" || w "i2c-dev 未加载" "sudo modprobe i2c-dev"
lsmod | grep -q '^i2c_stub' && p "i2c-stub 已加载" || w "i2c-stub 未加载" "sudo modprobe i2c-stub chip_addr=0x48,0x53"

h "虚拟 I2C 总线"
BUS=""
for f in /sys/bus/i2c/devices/i2c-*/name; do
    if grep -qi 'stub' "$f" 2>/dev/null; then
        BUS="$(basename "$(dirname "$f")" | sed 's/i2c-//')"; break
    fi
done
if [ -n "$BUS" ]; then
    p "找到 stub 总线" "i2c-$BUS"
    [ -e "/dev/i2c-$BUS" ] && p "/dev/i2c-$BUS 存在" || w "/dev/i2c-$BUS 不存在" "sudo modprobe i2c-dev"
    if command -v i2cdetect >/dev/null; then
        OUT="$(i2cdetect -y "$BUS" 2>/dev/null || true)"
        echo "$OUT" | grep -q ' 48 ' && p "地址 0x48 可见（温度）" || w "地址 0x48 未见" "确认 modprobe 时带了 chip_addr=0x48"
        echo "$OUT" | grep -q ' 53 ' && p "地址 0x53 可见（加速度）" || w "地址 0x53 未见" "确认 modprobe 时带了 chip_addr=0x53"
    else
        f "i2cdetect" "sudo apt install i2c-tools"
    fi
else
    w "未找到 stub 总线" "sudo modprobe i2c-stub chip_addr=0x48,0x53"
fi

h "用户态与服务端依赖"
command -v python3 >/dev/null && p "python3" "$(python3 -V 2>&1)" || f "python3" "sudo apt install python3"
command -v socat   >/dev/null && p "socat（EXT-1 虚拟串口）" "$(socat -V 2>&1 | head -1)" || w "socat 未安装" "sudo apt install socat（阶段 5 才需要）"
command -v git     >/dev/null && p "git" "$(git --version | awk '{print $3}')" || w "git 未安装" "sudo apt install git"

h "调试工具（可选，打磨 debug 故事时用）"
command -v trace-cmd >/dev/null && p "trace-cmd（ftrace）" "已装" || w "trace-cmd 未装" "sudo apt install trace-cmd"
command -v perf      >/dev/null && p "perf" "已装" || w "perf 未装" "sudo apt install linux-tools-\$(uname -r)"
command -v strace    >/dev/null && p "strace" "已装" || w "strace 未装" "sudo apt install strace"

h "安全启动 / 内核锁定（影响自编模块加载）"
SB="unknown"
command -v mokutil >/dev/null && SB="$(mokutil --sb-state 2>/dev/null | head -1)"
if echo "$SB" | grep -qi 'enabled'; then
    w "Secure Boot 已启用" "自编模块可能被拒；BIOS 关闭或 sudo mokutil --disable-validation"
else
    p "Secure Boot 状态" "$SB"
fi
if [ -r /sys/kernel/security/lockdown ]; then
    LK="$(cat /sys/kernel/security/lockdown 2>/dev/null)"
    case "$LK" in
        *integrity*|*confidentiality*) w "内核 lockdown 已开" "可能阻止 insmod 未签名模块" ;;
        *) p "内核 lockdown" "$LK" ;;
    esac
fi

h "项目结构"
for d in kernel user server scripts docs; do
    [ -d "$ROOT/$d" ] && p "目录 $d" || w "目录 $d 缺失" "检查项目是否完整拷贝"
done
[ -f "$ROOT/DESIGN.md" ] && p "DESIGN.md" || f "DESIGN.md 缺失" "设计文档未找到（应在项目根目录）"
[ -f "$ROOT/docs/ENV_SETUP.md" ] && p "ENV_SETUP.md" || w "ENV_SETUP.md 缺失" "环境清单未找到"

h "汇总"
printf '  %sPASS %d%s | %sWARN %d%s | %sFAIL %d%s\n' "$GREEN" "$PASS" "$NC" "$YELLOW" "$WARN" "$NC" "$RED" "$FAIL" "$NC"
if [ "$FAIL" -gt 0 ]; then
    printf '\n%s阶段 0 未通过：先解决 FAIL 项，再跑一次本脚本。%s\n' "$RED" "$NC"
    printf '排错手册: docs/ENV_SETUP.md §8 常见坑\n'
    exit 1
elif [ "$WARN" -gt 0 ]; then
    printf '\n%s阶段 0 基本通过（仅剩 WARN，多为可选/重启后需重载的项）。%s\n' "$YELLOW" "$NC"
    exit 0
else
    printf '\n%s阶段 0 全部通过，可以开工写阶段 1 代码。%s\n' "$GREEN" "$NC"
    exit 0
fi
