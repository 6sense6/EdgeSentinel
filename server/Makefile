# server TCP 接收服务端构建（用户态）
# 用法: cd server && make

CC ?= gcc
CFLAGS ?= -Wall -O2
# include 共享协议头 tlv_proto.h
CFLAGS += -I../include

server: server.c ../include/tlv_proto.h
	$(CC) $(CFLAGS) -o $@ server.c

clean:
	rm -f server

.PHONY: clean
