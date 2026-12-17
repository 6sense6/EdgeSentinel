# collector 采集守护进程构建（用户态，非内核模块）
# 用法: cd user/collector && make

CC ?= gcc
CFLAGS ?= -Wall -O2
# 用户态 include 共享头: temp_reading.h（内核 ABI）+ tlv_proto.h（协议）
CFLAGS += -I../../include
# 用 pthread + epoll
LDLIBS += -pthread

collector: collector.c ../../include/temp_reading.h ../../include/tlv_proto.h
	$(CC) $(CFLAGS) -o $@ collector.c $(LDLIBS)

clean:
	rm -f collector

.PHONY: clean
