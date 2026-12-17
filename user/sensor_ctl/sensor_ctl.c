// SPDX-License-Identifier: GPL-2.0
/**
 * @file sensor_ctl.c
 * @brief EdgeSentinel 温度传感器命令行测试工具
 *
 * @par 用法
 * @code
 *   ./sensor_ctl [设备]                      默认阻塞读一次
 *   ./sensor_ctl -n [设备]                   非阻塞读（O_NONBLOCK，无数据立即 -EAGAIN）
 *   ./sensor_ctl -p [设备]                   poll 轮询等待可读，读一次
 *   ./sensor_ctl -r <次数> [设备]            连续读 N 次，观察采样更新
 *   ./sensor_ctl -r <次数> -d <毫秒> [设备]  连续读，每次读之间 sleep 指定毫秒
 * @endcode
 *
 * 设备默认 /dev/temp_sensor。
 * 读到的数据是 struct temp_reading（ts_us + milli_c），与内核共享头文件。
 * -r 不加 -d 时连续读会读到同一份缓存（采样 500ms 一次，快速循环赶不上刷新）；
 * 加 -d 600 可看到 ts 时间戳逐次递增（每次读之间等 timer 采新数据）。
 *
 * @par 跨文件联动
 *   - kernel/temp_sensor/temp_sensor.c: 本工具通过 read() 消费驱动的采样缓存，
 *     对应驱动 temp_sensor_read()；-p 对应 temp_sensor_poll()。
 *   - include/temp_reading.h: read() 返回的 struct temp_reading 由此定义。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <stdint.h>

#include "temp_reading.h"

/**
 * @brief 打印用法。
 * @param prog 程序名（argv[0]）
 */
static void usage(const char *prog)
{
	fprintf(stderr,
		"用法: %s [-n|-p|-r N] [设备]\n"
		"  (无选项)   阻塞读一次\n"
		"  -n         非阻塞读一次（无数据返回 -EAGAIN）\n"
		"  -p         poll 等待可读后读一次\n"
		"  -r N       连续读 N 次\n"
		"  -d MS      （配合 -r）每次读之间 sleep MS 毫秒\n"
		"  设备默认 /dev/temp_sensor\n",
		prog);
}

/**
 * @brief 打开设备。
 *
 * @param path        设备路径
 * @param extra_flags 额外 open 标志（如 O_NONBLOCK）
 * @return 文件描述符；失败打印错误并退出。
 */
static int open_dev(const char *path, int extra_flags)
{
	int fd = open(path, O_RDONLY | extra_flags);
	if (fd < 0) {
		perror("open");
		exit(1);
	}
	return fd;
}

/**
 * @brief 读一次采样并打印。
 *
 * @param fd 设备文件描述符
 * @return 读到的字节数（负 = 出错，0 = EOF）。
 */
static ssize_t read_one(int fd)
{
	struct temp_reading rd;
	ssize_t n;

	n = read(fd, &rd, sizeof(rd));
	if (n < 0) {
		if (errno == EAGAIN)
			printf("[非阻塞] 暂无数据 (EAGAIN)\n");
		else
			perror("read");
		return n;
	}
	if (n == 0) {
		printf("read 返回 0 (EOF)\n");
		return 0;
	}

	/* milli_c 单位毫摄氏度 -> 摄氏度 */
	printf("ts=%lldus  temp=%lld mC (%.3f C)\n",
	       (long long)rd.ts_us, (long long)rd.milli_c,
	       rd.milli_c / 1000.0);
	return n;
}

/**
 * @brief 程序入口：解析选项，按 mode 执行阻塞/非阻塞/poll/连续读。
 *
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 0 成功；非 0 失败。
 * @note mode 取值: 0=阻塞 1=非阻塞 2=poll 3=连续。
 * @see open_dev(), read_one() —— 本函数调用。
 */
int main(int argc, char **argv)
{
	const char *dev = "/dev/temp_sensor";
	int mode = 0;	/* 0=阻塞 1=非阻塞 2=poll 3=连续 */
	int repeat = 1;
	int delay_ms = 0;
	int i;

	/* 解析参数 */
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n")) {
			mode = 1;
		} else if (!strcmp(argv[i], "-p")) {
			mode = 2;
		} else if (!strcmp(argv[i], "-r")) {
			if (i + 1 >= argc) { usage(argv[0]); return 1; }
			mode = 3;
			repeat = atoi(argv[++i]);
			if (repeat <= 0) { usage(argv[0]); return 1; }
		} else if (!strcmp(argv[i], "-d")) {
			if (i + 1 >= argc) { usage(argv[0]); return 1; }
			delay_ms = atoi(argv[++i]);
			if (delay_ms < 0) { usage(argv[0]); return 1; }
		} else if (argv[i][0] == '-') {
			usage(argv[0]);
			return 1;
		} else {
			dev = argv[i];
		}
	}

	if (mode == 1) {
		/* 非阻塞读 */
		int fd = open_dev(dev, O_NONBLOCK);
		read_one(fd);
		close(fd);
		return 0;
	}

	if (mode == 2) {
		/* poll 轮询 */
		int fd = open_dev(dev, 0);
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int ret = poll(&pfd, 1, 5000);	/* 5s 超时 */
		if (ret < 0) {
			perror("poll");
			close(fd);
			return 1;
		}
		if (ret == 0) {
			printf("poll 5s 超时，无数据\n");
			close(fd);
			return 1;
		}
		printf("poll 返回可读 (revents=0x%x)\n", pfd.revents);
		read_one(fd);
		close(fd);
		return 0;
	}

	/* 阻塞读（mode==0 读一次；mode==3 连续读） */
	{
		int fd = open_dev(dev, 0);
		for (i = 0; i < repeat; i++) {
			read_one(fd);
			if (delay_ms > 0 && i < repeat - 1)
				usleep(delay_ms * 1000);
		}
		close(fd);
	}

	return 0;
}
