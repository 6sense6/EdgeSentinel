# EdgeSentinel 软件看门狗驱动构建（内核模块）
# 用法: 在虚拟机里 cd kernel/edge_watchdog && make
# 依赖: linux-headers-$(uname -r)
# 模块名 edge_watchdog（避开内核自带 watchdog 框架模块同名冲突）

obj-m += edge_watchdog.o

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
