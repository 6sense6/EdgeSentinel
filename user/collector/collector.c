// SPDX-License-Identifier: GPL-2.0
/**
 * @file collector.c
 * @brief EdgeSentinel 采集守护进程
 *
 * @par 职责
 * 从 /dev/temp_sensor 阻塞读采样 -> 组 TLV 帧 -> TCP 上报 server。
 * 断线时帧入环形缓冲 + 落 cache.log，重连后按序重放，保证不丢数据。
 *
 * @par 跨文件联动
 *   - kernel/temp_sensor/temp_sensor.c: 本进程是驱动 .poll 的消费方，
 *     采集线程通过 epoll 监听 /dev/temp_sensor，被驱动的 wait_queue 唤醒后
 *     read() 读出一个 struct temp_reading（include/temp_reading.h）。
 *   - include/tlv_proto.h: make_temp_frame / make_hb_frame 用它组帧。
 *   - server/server.c: 上报的对端，TCP 连接 + TLV 帧由它解析。
 *
 * @par 线程模型（两线程）
 *   - 采集线程  epoll 监听 /dev/temp_sensor，阻塞 read 被驱动 wait_queue 唤醒
 *               （即 temp_sensor.c 里 .poll 的消费方）。
 *   - 上报线程  TLV 组帧 -> send()；发送失败则入环形缓冲，周期重连并重放。
 *
 * @note 为什么用两线程而不是单线程 select: 采集是"等待内核事件"（可能长时间
 *       阻塞在 read），上报是"网络 I/O + 定时重连"（有超时/重试节奏）。两者
 *       生命周期独立，拆开各自阻塞各自的，避免一处卡住拖累另一处。
 *
 * @note 环形缓冲为什么选环形而不是链式队列: 固定 256 条帧（约 3KB），零动态分配，
 *       写满覆盖最旧（井下设备内存有限，宁丢最旧不 OOM）。单生产者单消费者
 *       （采集线程只读 fd、上报线程只碰缓冲），用 mutex + cond 同步即可。
 *
 * @note 断线缓存 cache.log: 环形缓冲易失（进程被杀即丢），而井下设备断网可能
 *       持续数小时，256 条装不下。故断线期间每采一条帧同时追加 cache.log（落盘
 *       持久），重连后先重放 cache.log 再重放内存缓冲。两条互补：环形缓冲扛
 *       "短抖"零延迟，cache.log 扛"长断"持久不丢。
 *
 * @par 用法
 * @code
 *   ./collector [-d /dev/temp_sensor] [-H 127.0.0.1] [-p 8888]
 *               [-i 1] [-t 5] [-c cache.log]
 * @endcode
 *   -d 设备路径（默认 /dev/temp_sensor）
 *   -H 服务器地址（默认 127.0.0.1）
 *   -p 服务器端口（默认 8888）
 *   -i 设备 ID（默认 1）
 *   -t 心跳间隔秒（默认 5）
 *   -c 断线缓存文件（默认 cache.log）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "temp_reading.h"
#include "tlv_proto.h"

/* ── 可配置参数（命令行可覆盖） ── */
#define DEFAULT_DEV       "/dev/temp_sensor"
#define DEFAULT_HOST      "127.0.0.1"
#define DEFAULT_PORT      8888
#define DEFAULT_DEVICE_ID 1
#define DEFAULT_HB_SEC    5
#define DEFAULT_CACHE     "cache.log"

/* 环形缓冲容量: 256 条帧 */
#define RING_SLOTS        256

/* 重连间隔: 1s */
#define RECONNECT_USEC    1000000

/* 上报线程空闲轮询间隔（清空缓冲后短暂休息，避免空转占满 CPU） */
#define REPORT_IDLE_USEC  10000

/* ── 环形缓冲（单生产者单消费者 + mutex/cond） ── */
/**
 * @brief 帧环形缓冲。采集线程生产，上报线程消费，互斥由 lock 保证。
 */
struct ring {
	uint8_t  buf[RING_SLOTS][TLV_MAX_FRAME];  /**< 每条帧的存储区（定长，帧长见 len[]） */
	uint16_t len[RING_SLOTS];   /**< 每条帧的实际长度 */
	int      head;              /**< 生产者写位 */
	int      tail;              /**< 消费者读位 */
	int      count;             /**< 当前条目数 */
	int      dropped;           /**< 覆盖丢弃计数（诊断用） */
	pthread_mutex_t lock;       /**< 保护 head/tail/count/dropped */
	pthread_cond_t  not_empty;  /**< 非空条件变量，消费者空时等待 */
};

/* ── 全局运行上下文 ── */
static struct ring g_ring;
static volatile int g_stop = 0;         /**< SIGINT/SIGTERM 置位，两线程据此退出 */
static int g_sock = -1;                 /**< 上报线程专属 socket（单线程访问，无需锁） */
static volatile int g_connected = 0;    /**< 连接状态：上报线程写，采集线程只读（跨线程标志） */

static const char *g_dev_path  = DEFAULT_DEV;
static const char *g_host      = DEFAULT_HOST;
static const char *g_cache     = DEFAULT_CACHE;
static int         g_port      = DEFAULT_PORT;
static uint32_t    g_device_id = DEFAULT_DEVICE_ID;
static int         g_hb_sec    = DEFAULT_HB_SEC;

/* ── 环形缓冲操作 ── */

/**
 * @brief 初始化环形缓冲（互斥锁 + 条件变量）。
 *
 * @param r 待初始化的环形缓冲
 */
static void ring_init(struct ring *r)
{
	memset(r, 0, sizeof(*r));
	pthread_mutex_init(&r->lock, NULL);
	pthread_cond_init(&r->not_empty, NULL);
}

/**
 * @brief 生产一条帧入环形缓冲；满则覆盖最旧一条并计数。
 *
 * @param r     环形缓冲
 * @param frame 帧数据
 * @param len   帧长度
 * @see report_thread(), collect_thread() —— 生产调用方。
 */
static void ring_push(struct ring *r, const uint8_t *frame, size_t len)
{
	pthread_mutex_lock(&r->lock);
	if (r->count == RING_SLOTS) {
		/* 满: 丢弃最旧（tail 前进），记录覆盖数 */
		r->tail = (r->tail + 1) % RING_SLOTS;
		r->count--;
		r->dropped++;
	}
	memcpy(r->buf[r->head], frame, len);
	r->len[r->head] = (uint16_t)len;
	r->head = (r->head + 1) % RING_SLOTS;
	r->count++;
	pthread_cond_signal(&r->not_empty);
	pthread_mutex_unlock(&r->lock);
}

/**
 * @brief 消费一条帧。
 *
 * @param r       环形缓冲
 * @param out     输出缓冲
 * @param out_cap 输出缓冲容量
 * @param empty_ok 1=无数据立即返回 0；否则阻塞等数据或退出信号
 * @return 帧长度；空且 empty_ok 返回 0；出错（越界）返回 -1。
 * @see report_thread() —— 消费调用方。
 */
static ssize_t ring_pop(struct ring *r, uint8_t *out, size_t out_cap, int empty_ok)
{
	size_t len;

	pthread_mutex_lock(&r->lock);
	if (r->count == 0) {
		if (empty_ok) {
			pthread_mutex_unlock(&r->lock);
			return 0;
		}
		while (r->count == 0 && !g_stop)
			pthread_cond_wait(&r->not_empty, &r->lock);
		if (r->count == 0) {
			pthread_mutex_unlock(&r->lock);
			return 0;   /* 退出信号 */
		}
	}
	len = r->len[r->tail];
	if (len > out_cap) {
		pthread_mutex_unlock(&r->lock);
		return -1;
	}
	memcpy(out, r->buf[r->tail], len);
	r->tail = (r->tail + 1) % RING_SLOTS;
	r->count--;
	pthread_mutex_unlock(&r->lock);
	return (ssize_t)len;
}

/* ── 帧构造辅助 ── */

/**
 * @brief 组一条 TEMP_DATA 帧（小端 timestamp + milli_c）。
 *
 * @param rd   采样数据（struct temp_reading，来自 read /dev/temp_sensor）
 * @param frame 输出帧缓冲
 * @param cap   帧缓冲容量
 * @return 帧长；0 表示失败。
 * @see include/tlv_proto.h::tlv_build() —— 实际组帧。
 */
static size_t make_temp_frame(const struct temp_reading *rd,
			      uint8_t *frame, size_t cap)
{
	uint8_t payload[TLV_TEMP_PAYLOAD_LEN];
	int64_t ts = (int64_t)rd->ts_us;
	int32_t mc = (int32_t)rd->milli_c;

	/* 小端写入，与 server 端读法一一对应（server.c 的 handle_temp） */
	memcpy(payload,      &ts, sizeof(ts));
	memcpy(payload + 8,  &mc, sizeof(mc));

	return tlv_build(TLV_TYPE_TEMP_DATA, payload,
			 TLV_TEMP_PAYLOAD_LEN, frame, cap);
}

/**
 * @brief 组一条 HEARTBEAT 帧（device_id + uptime_sec）。
 *
 * @param uptime_sec 进程运行秒数
 * @param frame 输出帧缓冲
 * @param cap   帧缓冲容量
 * @return 帧长；0 表示失败。
 * @see include/tlv_proto.h::tlv_build() —— 实际组帧。
 */
static size_t make_hb_frame(uint32_t uptime_sec,
			    uint8_t *frame, size_t cap)
{
	uint8_t payload[TLV_HEARTBEAT_PAYLOAD_LEN];
	uint32_t id = g_device_id;

	memcpy(payload,      &id,         sizeof(id));
	memcpy(payload + 4,  &uptime_sec, sizeof(uptime_sec));

	return tlv_build(TLV_TYPE_HEARTBEAT, payload,
			 TLV_HEARTBEAT_PAYLOAD_LEN, frame, cap);
}

/* ── TCP 发送辅助 ── */

/**
 * @brief 发送完整 buf。send 可能只发一部分（TCP 缓冲满了），必须循环直到全部发出。
 *
 * @param sock socket 描述符
 * @param buf  数据
 * @param len  字节数
 * @return 0 成功；-1 失败（断线/超时）。
 */
static int send_all(int sock, const uint8_t *buf, size_t len)
{
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(sock, buf + off, len - off, 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		off += (size_t)n;
	}
	return 0;
}

/**
 * @brief 断线期间把一帧追加到 cache.log（落盘持久）。
 *
 * @param frame 帧数据
 * @param len   帧长度
 * @note 失败静默忽略：磁盘满/无权限不该让采集线程崩掉，最多丢这一条。
 * @see collect_thread() —— 断线时调用；cache_replay() —— 重连后读回。
 */
static void cache_append(const uint8_t *frame, size_t len)
{
	FILE *fp = fopen(g_cache, "ab");
	if (!fp)
		return;
	fwrite(frame, 1, len, fp);
	fclose(fp);
}

/**
 * @brief 重连成功后重放 cache.log 里的断线帧，读完清空。
 *
 * @param sock 已建立连接的 socket
 * @return 重放条数（诊断用）。
 * @see report_thread() —— 重连成功后调用；send_all() —— 逐帧发送。
 */
static int cache_replay(int sock)
{
	FILE *fp = fopen(g_cache, "rb");
	uint8_t *buf;
	long fsz;
	int count = 0;

	if (!fp)
		return 0;

	fseek(fp, 0, SEEK_END);
	fsz = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (fsz <= 0) {
		fclose(fp);
		return 0;
	}

	buf = malloc((size_t)fsz);
	if (!buf) {
		fclose(fp);
		return 0;
	}
	if (fread(buf, 1, (size_t)fsz, fp) != (size_t)fsz) {
		free(buf);
		fclose(fp);
		return 0;
	}
	fclose(fp);

	/* 逐帧解析: 每帧靠 0x55 0xAA 定界 + len 字段跳转到下一帧 */
	{
		long pos = 0;
		while (pos + TLV_PAYLOAD_OFF <= fsz) {
			uint16_t len;
			long frame_len;

			if (buf[pos] != TLV_SYNC0 || buf[pos + 1] != TLV_SYNC1)
				break;   /* 数据损坏，停止重放 */

			len = tlv_get_len(&buf[pos]);
			frame_len = TLV_PAYLOAD_OFF + len + 2;
			if (pos + frame_len > fsz)
				break;

			if (send_all(sock, &buf[pos], (size_t)frame_len) < 0) {
				free(buf);
				return count;   /* 又断线，剩余留待下次 */
			}
			count++;
			pos += frame_len;
		}
	}

	free(buf);
	/* 重放完清空；失败忽略（下次启动最多重复重放几条，不致命） */
	(void)truncate(g_cache, 0);
	return count;
}

/* ── 上报线程 ── */

/**
 * @brief 上报线程主循环。
 *
 * @param arg 未使用
 * @return NULL。
 *
 * 流程:
 *   1) 建立 TCP 连接（失败则睡 RECONNECT_USEC 重试）
 *   2) 重连成功后先重放 cache.log 断线缓存 + 环形缓冲积压帧
 *   3) 之后持续 send 环形缓冲新帧；send 失败(断线)回到重连流程
 * 心跳: 距上次心跳超过 g_hb_sec 就插一条心跳帧。
 *
 * @note 为什么断线时数据同时进"环形缓冲"和"cache.log": 见文件头注释。
 * @see cache_replay(), ring_pop(), send_all() —— 本函数调用；
 *      collect_thread() —— 并行线程，经 g_ring / g_connected 协作。
 */
static void *report_thread(void *arg)
{
	(void)arg;
	struct sockaddr_in addr;
	struct timeval tv;
	uint8_t frame[TLV_MAX_FRAME];
	ssize_t n;
	time_t start = time(NULL);
	time_t last_hb = 0;
	int connected = 0;

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)g_port);
	if (inet_pton(AF_INET, g_host, &addr.sin_addr) != 1) {
		fprintf(stderr, "collector: 无效地址 %s\n", g_host);
		return NULL;
	}
	tv.tv_sec = 2;   /* 发送超时 2s，避免断线时 send 永久阻塞 */
	tv.tv_usec = 0;

	/* 心跳首帧：报告运行秒数 */
	{
		uint32_t up = (uint32_t)(time(NULL) - start);
		size_t fl = make_hb_frame(up, frame, sizeof(frame));
		ring_push(&g_ring, frame, fl);
		last_hb = time(NULL);
	}

	while (!g_stop) {
		/* 1) 建立/重连 TCP */
		if (!connected) {
			int s = socket(AF_INET, SOCK_STREAM, 0);
			if (s < 0) {
				perror("socket");
				break;
			}
			setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
			if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
				fprintf(stderr,
					"collector: 连接 %s:%d 失败(%s)，1s 后重试\n",
					g_host, g_port, strerror(errno));
				close(s);
				usleep(RECONNECT_USEC);
				continue;
			}
			g_sock = s;
			connected = 1;
			g_connected = 1;
			fprintf(stderr, "collector: 已连接 %s:%d\n", g_host, g_port);

			/* 2) 重连成功: 先重放断线缓存，再重放环形缓冲积压帧 */
			{
				int rc = cache_replay(g_sock);
				if (rc > 0)
					fprintf(stderr, "collector: 重放 cache.log %d 帧\n", rc);
			}
			while ((n = ring_pop(&g_ring, frame, sizeof(frame), 1)) > 0) {
				if (send_all(g_sock, frame, (size_t)n) < 0)
					goto broken;
			}
		}

		/* 3) 心跳检查 */
		{
			time_t now = time(NULL);
			if (now - last_hb >= g_hb_sec) {
				uint32_t up = (uint32_t)(now - start);
				size_t fl = make_hb_frame(up, frame, sizeof(frame));
				if (send_all(g_sock, frame, fl) < 0)
					goto broken;
				last_hb = now;
			}
		}

		/* 4) 发送环形缓冲里的采样帧（限批量，避免饿死心跳/重连检查） */
		{
			int batch = 0;
			while (batch < 64 &&
			       (n = ring_pop(&g_ring, frame, sizeof(frame), 1)) > 0) {
				if (send_all(g_sock, frame, (size_t)n) < 0)
					goto broken;
				batch++;
			}
		}

		/* 5) 短暂休息，避免空转占满 CPU */
		usleep(REPORT_IDLE_USEC);
		continue;

broken:
		/* 断线: 关 socket，置未连接，下次循环走重连流程 */
		fprintf(stderr, "collector: 连接断开，数据将入缓冲待重放\n");
		close(g_sock);
		g_sock = -1;
		connected = 0;
		g_connected = 0;
	}

	if (connected) {
		close(g_sock);
		g_sock = -1;
	}
	return NULL;
}

/* ── 采集线程 ── */

/**
 * @brief 采集线程：epoll 监听 /dev/temp_sensor，阻塞 read 采样 -> 组帧。
 *
 * @param arg 未使用
 * @return NULL。
 *
 * 数据进环形缓冲（易失）+ 断线时落 cache.log（持久）。
 * 断线状态读全局 g_connected（上报线程维护），采集线程只读不写。
 *
 * @see kernel/temp_sensor/temp_sensor.c::temp_sensor_poll() —— 本线程 epoll 消费其唤醒；
 *      ring_push(), cache_append() —— 本函数调用。
 */
static void *collect_thread(void *arg)
{
	(void)arg;
	int fd, epfd;
	struct epoll_event ev, events[4];
	struct temp_reading rd;
	uint8_t frame[TLV_MAX_FRAME];

	fd = open(g_dev_path, O_RDONLY);
	if (fd < 0) {
		perror("open dev");
		return NULL;
	}

	epfd = epoll_create1(0);
	if (epfd < 0) {
		perror("epoll_create1");
		close(fd);
		return NULL;
	}

	ev.events = EPOLLIN;
	ev.data.fd = fd;
	if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
		perror("epoll_ctl");
		close(epfd);
		close(fd);
		return NULL;
	}

	while (!g_stop) {
		int nfds = epoll_wait(epfd, events, 4, 1000);
		int i;

		for (i = 0; i < nfds; i++) {
			size_t fl;

			if (!(events[i].events & EPOLLIN))
				continue;
			/* 阻塞读被驱动 wake_up 唤醒，读到一条完整采样 */
			if (read(fd, &rd, sizeof(rd)) != (ssize_t)sizeof(rd))
				continue;   /* 读到不完整/出错，丢弃等下一拍 */

			fl = make_temp_frame(&rd, frame, sizeof(frame));
			if (fl == 0)
				continue;

			/* 断线期间才落盘，在线时只进内存缓冲（避免磁盘写放大） */
			if (!g_connected)
				cache_append(frame, fl);
			ring_push(&g_ring, frame, fl);
		}
	}

	close(epfd);
	close(fd);
	return NULL;
}

/* ── 主函数 ── */

/**
 * @brief 打印用法。
 * @param prog 程序名（argv[0]）
 */
static void usage(const char *prog)
{
	fprintf(stderr,
		"用法: %s [-d 设备] [-H 地址] [-p 端口] [-i 设备ID] [-t 心跳秒] [-c 缓存文件]\n"
		"  -d 设备路径      (默认 %s)\n"
		"  -H 服务器地址    (默认 %s)\n"
		"  -p 服务器端口    (默认 %d)\n"
		"  -i 设备 ID       (默认 %u)\n"
		"  -t 心跳间隔秒    (默认 %d)\n"
		"  -c 断线缓存文件  (默认 %s)\n",
		prog, DEFAULT_DEV, DEFAULT_HOST, DEFAULT_PORT,
		DEFAULT_DEVICE_ID, DEFAULT_HB_SEC, DEFAULT_CACHE);
}

/**
 * @brief 信号处理器：置 g_stop，让两线程退出主循环。
 * @param sig 信号（未使用）
 */
static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

/**
 * @brief 程序入口：解析参数、注册信号、起采集/上报两线程并 join。
 *
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 0 成功；非 0 失败。
 * @see collect_thread(), report_thread() —— 本函数创建并等待它们。
 */
int main(int argc, char **argv)
{
	pthread_t tid_collect, tid_report;
	int i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-d") && i + 1 < argc) g_dev_path = argv[++i];
		else if (!strcmp(argv[i], "-H") && i + 1 < argc) g_host = argv[++i];
		else if (!strcmp(argv[i], "-p") && i + 1 < argc) g_port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-i") && i + 1 < argc) g_device_id = (uint32_t)atoi(argv[++i]);
		else if (!strcmp(argv[i], "-t") && i + 1 < argc) g_hb_sec = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-c") && i + 1 < argc) g_cache = argv[++i];
		else { usage(argv[0]); return 1; }
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	ring_init(&g_ring);

	if (pthread_create(&tid_report, NULL, report_thread, NULL) != 0) {
		perror("pthread_create report");
		return 1;
	}
	if (pthread_create(&tid_collect, NULL, collect_thread, NULL) != 0) {
		perror("pthread_create collect");
		return 1;
	}

	pthread_join(tid_collect, NULL);
	pthread_join(tid_report, NULL);

	return 0;
}
