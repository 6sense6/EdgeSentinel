// SPDX-License-Identifier: GPL-2.0
/*
 * sensor_ctl.c - EdgeSentinel 测试工具（Day 2 版）
 *
 * 用法:
 *   ./sensor_ctl [设备]                默认阻塞读一次
 *   ./sensor_ctl -n [设备]             非阻塞读（O_NONBLOCK，无数据立即 -EAGAIN）
 *   ./sensor_ctl -p [设备]             poll 轮询等待可读，读一次
 *   ./sensor_ctl -r <次数> [设备]      连续读 N 次，观察采样更新
 *   ./sensor_ctl -r <次数> -d <毫秒> [设备]  连续读，每次读之间 sleep 指定毫秒
 *
 * 设备默认 /dev/temp_sensor。
 * 读到的数据是 struct temp_reading（ts_us + milli_c），与内核共享头文件。
 * -r 不加 -d 时连续读会读到同一份缓存（采样 500ms 一次，快速循环赶不上刷新）；
 * 加 -d 600 可看到 ts 时间戳逐次递增（每次读之间等 timer 采新数据）。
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

/* 打开设备，flags 可加 O_NONBLOCK */
static int open_dev(const char *path, int extra_flags)
{
	int fd = open(path, O_RDONLY | extra_flags);
	if (fd < 0) {
		perror("open");
		exit(1);
	}
	return fd;
}

/* 读一次并打印，返回读到的字节数（负 = 出错） */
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
