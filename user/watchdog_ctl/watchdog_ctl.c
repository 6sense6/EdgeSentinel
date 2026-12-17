// SPDX-License-Identifier: GPL-2.0
/**
 * @file watchdog_ctl.c
 * @brief EdgeSentinel 看门狗测试工具
 *
 * @par 用法
 * @code
 *   ./watchdog_ctl                打开 /dev/watchdog，喂一次狗后退出
 *   ./watchdog_ctl -l <秒>        循环喂狗 <秒> 秒（模拟守护进程保活）
 *   ./watchdog_ctl -s <秒>        设置超时时间为 <秒>
 *   ./watchdog_ctl -g             读取当前超时时间
 *   ./watchdog_ctl -t             故意不喂狗，等超时看 panic（谨慎！会重启虚拟机）
 * @endcode
 *
 * @par 跨文件联动
 *   - kernel/edge_watchdog/edge_watchdog.c 的 watchdog_ioctl(): 本工具通过
 *     标准 WDIOC_* 命令与之交互，喂狗 = ioctl(fd, WDIOC_KEEPALIVE, 0)，
 *     本质是让驱动 mod_timer 续期。
 *   - 使用内核标准 ioctl（WDIOC_*）而非自造命令，头文件 <linux/watchdog.h>
 *     在用户态同样可用（WDIOC 宏是通用的）。
 *
 * @note -t 会触发 panic，导致虚拟机挂起/重启，务必在打快照后、且不需要
 *       保存现场时使用。演示 panic 前先确认没有未保存的工作。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/watchdog.h>

/**
 * @brief 打印用法。
 * @param prog 程序名（argv[0]）
 */
static void usage(const char *prog)
{
	fprintf(stderr,
		"用法: %s [选项]\n"
		"  (无选项)   喂一次狗后退出\n"
		"  -l 秒      循环喂狗指定秒数（模拟守护进程保活）\n"
		"  -s 秒      设置超时时间\n"
		"  -g         读取当前超时时间\n"
		"  -t         故意不喂狗，等超时触发 panic（谨慎！会重启虚拟机）\n",
		prog);
}

/**
 * @brief 程序入口：解析选项、打开 /dev/watchdog、按 mode 执行对应 ioctl。
 *
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 0 成功；非 0 失败。
 * @note mode 取值: 0=喂一次 1=循环喂 2=设超时 3=读超时 4=等 panic。
 * @see kernel/edge_watchdog/edge_watchdog.c::watchdog_ioctl() —— 通过 ioctl 交互。
 */
int main(int argc, char **argv)
{
	const char *dev = "/dev/watchdog";
	int fd;
	int opt;
	int timeout = 0;
	int mode = 0;	/* 0=喂一次 1=循环喂 2=设超时 3=读超时 4=等panic */

	while ((opt = getopt(argc, argv, "l:s:gth")) != -1) {
		switch (opt) {
		case 'l':
			mode = 1;
			timeout = atoi(optarg);
			break;
		case 's':
			mode = 2;
			timeout = atoi(optarg);
			break;
		case 'g':
			mode = 3;
			break;
		case 't':
			mode = 4;
			break;
		case 'h':
		default:
			usage(argv[0]);
			return 1;
		}
	}

	fd = open(dev, O_WRONLY);
	if (fd < 0) {
		perror("open /dev/watchdog");
		return 1;
	}

	switch (mode) {
	case 1: {	/* 循环喂狗 */
		int i;
		printf("循环喂狗 %d 秒（每 1 秒一次）\n", timeout);
		for (i = 0; i < timeout; i++) {
			if (ioctl(fd, WDIOC_KEEPALIVE, 0) < 0) {
				perror("WDIOC_KEEPALIVE");
				close(fd);
				return 1;
			}
			sleep(1);
		}
		printf("喂狗 %d 秒完成\n", timeout);
		break;
	}
	case 2: {	/* 设超时 */
		int val = timeout;
		printf("设置超时 %d 秒\n", val);
		if (ioctl(fd, WDIOC_SETTIMEOUT, &val) < 0) {
			perror("WDIOC_SETTIMEOUT");
			close(fd);
			return 1;
		}
		/* 设完再喂一次，让新超时生效 */
		ioctl(fd, WDIOC_KEEPALIVE, 0);
		break;
	}
	case 3: {	/* 读超时 */
		int val = 0;
		if (ioctl(fd, WDIOC_GETTIMEOUT, &val) < 0) {
			perror("WDIOC_GETTIMEOUT");
			close(fd);
			return 1;
		}
		printf("当前超时: %d 秒\n", val);
		break;
	}
	case 4: {	/* 故意不喂狗等 panic */
		int val = 3;	/* 设成最短 3 秒，演示时等 3 秒即可 */
		printf("警告: 即将触发 panic，虚拟机将挂起/重启！\n");
		printf("设置超时 3 秒，不喂狗，等待超时 panic...\n");
		fflush(stdout);
		ioctl(fd, WDIOC_SETTIMEOUT, &val);
		/* 打开后不喂狗，3 秒后驱动 panic */
		sleep(10);
		printf("（不应执行到这里：若看到这行说明 panic 未触发）\n");
		break;
	}
	default:	/* 喂一次 */
		printf("喂狗一次\n");
		if (ioctl(fd, WDIOC_KEEPALIVE, 0) < 0) {
			perror("WDIOC_KEEPALIVE");
			close(fd);
			return 1;
		}
		break;
	}

	close(fd);
	return 0;
}
