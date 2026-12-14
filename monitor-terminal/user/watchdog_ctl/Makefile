# watchdog_ctl 测试工具构建（用户态，非内核模块）
# 用法: cd user/watchdog_ctl && make

CC ?= gcc
CFLAGS ?= -Wall -O2

watchdog_ctl: watchdog_ctl.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f watchdog_ctl

.PHONY: clean
