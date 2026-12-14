# EdgeSentinel temp_sensor 驱动构建（内核模块）
# 用法: 在虚拟机里 cd kernel/temp_sensor && make
# 依赖: linux-headers-$(uname -r)

obj-m += temp_sensor.o

KDIR ?= /lib/modules/$(shell uname -r)/build

# 内核侧 include 共享 ABI 头文件 temp_reading.h（位于 include/）
# 用 $(src) 而非 $(CURDIR)：kbuild 递归后 CURDIR 指向内核源码目录，$(src) 恒指向模块目录
ccflags-y += -I$(src)/../../include

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
