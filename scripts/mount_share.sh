#!/usr/bin/env bash
# [已弃用] 本项目不再使用 VMware 共享文件夹方案。
# 现行工作流: Ubuntu ~/monitor-terminal 用 VS Code Remote-SSH 直接编辑，
#             Windows ↔ Ubuntu 传输用 Xftp(SFTP)/scp，详见 docs/WORKFLOW.md。
# 本脚本仅作历史备选保留（若哪天改回共享目录再用）。
#
# 挂载 VMware 共享文件夹到 /mnt/hgfs（幂等，可重复执行）
# 前置: VMware 里已添加共享文件夹，名称 monitor-terminal（指向 Windows 桌面项目目录）
# 用法: sudo bash scripts/mount_share.sh
set -uo pipefail

GREEN=$'\033[1;32m'; YELLOW=$'\033[1;33m'; RED=$'\033[1;31m'; NC=$'\033[0m'
ok()   { printf '%s[ OK ]%s %s\n' "$GREEN" "$NC" "$*"; }
warn() { printf '%s[WARN]%s %s\n' "$YELLOW" "$NC" "$*"; }
die()  { printf '%s[FAIL]%s %s\n' "$RED" "$NC" "$*"; exit 1; }

[ "$(id -u)" -eq 0 ] || die "请用 sudo 运行：sudo bash scripts/mount_share.sh"

MNT=/mnt/hgfs

# 1) open-vm-tools
if ! command -v vmhgfs-fuse >/dev/null 2>&1; then
    echo "==> 安装 open-vm-tools"
    apt install -y open-vm-tools || die "open-vm-tools 安装失败"
fi
ok "vmhgfs-fuse 可用"

# 2) 列出虚拟机可见的共享名（诊断用）
if command -v vmware-hgfsclient >/dev/null 2>&1; then
    SHARES="$(vmware-hgfsclient 2>/dev/null || true)"
    if [ -n "$SHARES" ]; then
        echo "==> 当前可见共享: $(echo "$SHARES" | tr '\n' ' ')"
    else
        warn "看不到任何共享：请确认 VMware 设置里已添加并勾选「总是启用」"
    fi
fi

# 3) 挂载点
mkdir -p "$MNT"

# 4) 已挂载则跳过
if mountpoint -q "$MNT" 2>/dev/null; then
    ok "$MNT 已挂载，跳过挂载动作"
else
    vmhgfs-fuse .host:/ "$MNT" -o subtype=vmhgfs-fuse,allow_other || die "挂载失败（检查共享是否启用）"
    ok "挂载完成: $MNT"
fi

# 5) fstab 持久化（去重）
if ! grep -q 'vmhgfs-fuse' /etc/fstab 2>/dev/null; then
    printf '.host:/  %s  fuse.vmhgfs-fuse  allow_other,defaults  0 0\n' "$MNT" >> /etc/fstab
    ok "已写入 /etc/fstab（重启自动挂载）"
else
    ok "/etc/fstab 已存在配置，跳过"
fi

# 6) 验证项目目录
PROJ="$MNT/monitor-terminal"
echo
if [ -d "$PROJ" ]; then
    ok "项目目录可见: $PROJ"
    ls -1 "$PROJ" | sed 's/^/    /'
    echo
    echo "VS Code Remote-SSH 里打开这个路径: $PROJ"
    if [ -d "$PROJ/kernel" ]; then
        ok "项目骨架完整"
    else
        warn "未看到 kernel/ 目录，确认共享名是否为 monitor-terminal 且指向项目根目录"
    fi
else
    warn "未找到 $PROJ"
    echo "  1) 确认 VMware 共享名是 monitor-terminal（不是中文名）"
    echo "  2) 确认共享路径是「矿用设备状态监测终端」目录本身"
    echo "  3) 重新执行本脚本"
fi
