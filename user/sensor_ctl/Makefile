# sensor_ctl 测试工具构建（用户态，非内核模块）
# 用法: cd user/sensor_ctl && make

CC ?= gcc
CFLAGS ?= -Wall -O2
# 用户态 include 共享 ABI 头文件 temp_reading.h（位于 include/）
CFLAGS += -I../../include

sensor_ctl: sensor_ctl.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f sensor_ctl

.PHONY: clean
