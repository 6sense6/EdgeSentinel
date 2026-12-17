# EdgeSentinel 顶层构建入口
# 用法（Ubuntu 虚拟机内）:
#   make              # 编译全部（内核模块 + 用户态工具）
#   make kernel       # 只编内核模块
#   make user         # 只编用户态工具
#   make clean        # 清理
#   make checkpatch   # 代码风格检查（需要内核源码里的 checkpatch.pl）
#
# 单模块编译仍可 cd 到子目录 make（旧习惯兼容）

KERNEL_DIRS := temp_sensor edge_watchdog
USER_DIRS   := sensor_ctl collector watchdog_ctl

.PHONY: all kernel user server clean checkpatch

all: kernel user server

kernel:
	@for d in $(KERNEL_DIRS); do \
		echo "=== kernel/$$d ==="; \
		$(MAKE) -C kernel/$$d || exit 1; \
	done

user:
	@for d in $(USER_DIRS); do \
		echo "=== user/$$d ==="; \
		$(MAKE) -C user/$$d || exit 1; \
	done

server:
	@echo "=== server ==="; \
	$(MAKE) -C server || exit 1

clean:
	@for d in $(KERNEL_DIRS); do \
		$(MAKE) -C kernel/$$d clean; \
	done
	@for d in $(USER_DIRS); do \
		$(MAKE) -C user/$$d clean; \
	done
	@$(MAKE) -C server clean

# checkpatch 在 Ubuntu 虚拟机上跑（Windows 上没有）
checkpatch:
	@CKP=/lib/modules/$$(uname -r)/build/scripts/checkpatch.pl; \
	if [ ! -f "$$CKP" ]; then \
		echo "checkpatch.pl 未找到，请先安装 linux-headers-$$(uname -r)"; \
		exit 1; \
	fi; \
	for f in kernel/*/*.c; do \
		[ -f "$$f" ] || continue; \
		echo "========== $$f =========="; \
		"$$CKP" --no-tree --strict -f "$$f" && echo "  -> PASS" || echo "  -> 有 warning，请修"; \
	done; \
	echo "========== 完成 =========="