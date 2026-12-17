// SPDX-License-Identifier: GPL-2.0
/**
 * @file server.c
 * @brief EdgeSentinel TCP 接收服务端
 *
 * @par 职责
 * 单线程 TCP 监听，接收 collector 上报的 TLV 帧 -> 校验 CRC ->
 * 打印到终端 + 追加 data.csv。约 80 行 C，无外部依赖。
 *
 * @par 跨文件联动
 *   - include/tlv_proto.h: tlv_verify_crc / tlv_get_len / tlv_get_type
 *     在此解析、校验 collector 组好的帧。
 *   - user/collector/collector.c: 本进程是它的上报对端，两者共享同一份
 *     协议头，保证组帧/解析/CRC 一致。
 *
 * @note 为什么单线程就够: L0 只有一个 collector 客户端、数据量小（500ms 一条
 *       采样 + 5s 一条心跳），单线程 + 阻塞 accept/recv 足够清晰。
 *
 * @note 收包为什么必须按字节流处理: TCP 是字节流，没有消息边界。一次 recv
 *       可能收到半帧、一帧半、或好几帧。所以用"缓冲 + 状态机"逐字节推进：
 *       找到 0x55 0xAA 帧头 -> 读 type+len -> 按 len 收完整 payload+CRC ->
 *       校验通过则处理。这是 TLV 协议在流式传输下的标准做法。
 *
 * @par 用法
 * @code
 *   ./server [-p 8888] [-o data.csv]
 * @endcode
 *   -p 监听端口（默认 8888）
 *   -o 输出 CSV 文件（默认 data.csv）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "tlv_proto.h"

#define DEFAULT_PORT 8888
#define DEFAULT_CSV  "data.csv"
#define RECV_BUF_SIZE 4096

static volatile int g_stop = 0;

/**
 * @brief 信号处理器：置 g_stop，退出主循环。
 * @param sig 信号（未使用）
 */
static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

/**
 * @brief 解析并打印一条心跳帧。
 *
 * @param payload 帧 payload（不含帧头/len/CRC）
 * @param len     payload 长度
 * @see handle_frame() —— 按 type 分发到本函数。
 */
static void handle_heartbeat(const uint8_t *payload, uint16_t len)
{
	uint32_t device_id, uptime;

	if (len < TLV_HEARTBEAT_PAYLOAD_LEN)
		return;
	memcpy(&device_id, payload, 4);
	memcpy(&uptime, payload + 4, 4);
	printf("[HEARTBEAT] device=%u uptime=%us\n", device_id, uptime);
}

/**
 * @brief 解析并打印一条温度采样，并追加到 CSV。
 *
 * @param payload 帧 payload
 * @param len     payload 长度
 * @param csv     输出 CSV 文件流（可为 NULL）
 * @note 小端读法，与 collector 的 make_temp_frame() 写入方式一一对应。
 * @see handle_frame() —— 按 type 分发到本函数。
 */
static void handle_temp(const uint8_t *payload, uint16_t len, FILE *csv)
{
	int64_t ts;
	int32_t milli_c;

	if (len < TLV_TEMP_PAYLOAD_LEN)
		return;
	memcpy(&ts, payload, 8);
	memcpy(&milli_c, payload + 8, 4);

	printf("[TEMP] ts=%lldus  temp=%d mC (%.3f C)\n",
	       (long long)ts, milli_c, milli_c / 1000.0);

	if (csv)
		fprintf(csv, "%lld,%d\n", (long long)ts, milli_c);
}

/**
 * @brief 处理一帧完整 TLV：校验 CRC 后按 type 分发。
 *
 * @param frame     指向帧头
 * @param frame_len 整帧长度
 * @param csv       输出 CSV 文件流
 * @see include/tlv_proto.h::tlv_verify_crc(), ::tlv_get_type(), ::tlv_get_len()。
 */
static void handle_frame(const uint8_t *frame, size_t frame_len, FILE *csv)
{
	uint8_t type;
	uint16_t len;

	if (!tlv_verify_crc(frame, frame_len)) {
		fprintf(stderr, "[WARN] CRC 校验失败，丢弃一帧\n");
		return;
	}

	type = tlv_get_type(frame);
	len = tlv_get_len(frame);

	switch (type) {
	case TLV_TYPE_HEARTBEAT:
		handle_heartbeat(&frame[TLV_PAYLOAD_OFF], len);
		break;
	case TLV_TYPE_TEMP_DATA:
		handle_temp(&frame[TLV_PAYLOAD_OFF], len, csv);
		break;
	default:
		printf("[UNKNOWN] type=0x%02x len=%u\n", type, len);
		break;
	}
}

/**
 * @brief 从字节流缓冲里尽量抽出一帧完整 TLV，返回消耗的字节数。
 *
 * @param buf           字节流缓冲
 * @param n             缓冲有效字节数
 * @param frame_out     输出：抽出的完整帧
 * @param frame_len_out 输出：整帧长度（0 表示本次没抽出完整帧）
 * @return 消耗的字节数（>=1，供调用方前移缓冲）；不够一帧返回 0（等下次 recv）。
 *
 * 状态机: 找帧头 0x55 0xAA -> 读 len -> 等 payload+crc 到齐。
 * 同步恢复: 若开头不是帧头（脏字节/错位），返回 1 表示"跳过 1 字节再找"，
 * 由调用方前移缓冲，避免卡死。注意与"帧没收全返回 0"区分。
 *
 * @see include/tlv_proto.h::tlv_get_len() —— 读帧长度。
 */
static size_t extract_frame(const uint8_t *buf, size_t n,
			    uint8_t *frame_out, size_t *frame_len_out)
{
	size_t i;

	if (n < TLV_PAYLOAD_OFF)
		return 0;

	/* 开头就是帧头：直接解析 */
	for (i = 0; i + TLV_PAYLOAD_OFF <= n; i++) {
		if (buf[i] != TLV_SYNC0 || buf[i + 1] != TLV_SYNC1)
			continue;

		{
			uint16_t len = tlv_get_len(&buf[i]);
			size_t total;

			if (len > TLV_MAX_PAYLOAD) {
				/* 非法长度：跳过这个假帧头，继续找下一个 */
				continue;
			}
			total = TLV_PAYLOAD_OFF + len + 2;
			if (i + total > n)
				return 0;   /* 帧未收全，等更多数据 */

			memcpy(frame_out, &buf[i], total);
			*frame_len_out = total;
			return i + total;
		}
	}

	/*
	 * 到这里：缓冲里没有合法帧头（全是脏字节），
	 * 返回 1 让调用方跳过 1 字节继续，实现同步恢复。
	 * 用 *frame_len_out = 0 标记"不是完整帧"，调用方据此区分。
	 */
	*frame_len_out = 0;
	return 1;
}

/**
 * @brief 程序入口：解析参数、监听端口、单客户端循环收包解析。
 *
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 0 成功；非 0 失败。
 * @see extract_frame(), handle_frame() —— 收包解析链路。
 */
int main(int argc, char **argv)
{
	const char *csv_path = DEFAULT_CSV;
	int port = DEFAULT_PORT;
	int listen_fd, conn_fd;
	struct sockaddr_in addr;
	FILE *csv = NULL;
	uint8_t rbuf[RECV_BUF_SIZE];            /* recv 临时缓冲 */
	uint8_t frame_buf[TLV_MAX_FRAME * 4];   /* 跨 recv 的持久帧缓冲 */
	size_t frame_buf_len = 0;               /* 帧缓冲当前有效字节数 */
	uint8_t frame[TLV_MAX_FRAME];           /* 抽出的单帧 */
	int i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-o") && i + 1 < argc) csv_path = argv[++i];
		else { fprintf(stderr, "用法: %s [-p 端口] [-o csv]\n", argv[0]); return 1; }
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (listen_fd < 0) { perror("socket"); return 1; }

	{
		int one = 1;
		setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	}

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons((uint16_t)port);

	if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind");
		return 1;
	}
	if (listen(listen_fd, 4) < 0) {
		perror("listen");
		return 1;
	}

	printf("server: 监听 0.0.0.0:%d，输出 CSV: %s\n", port, csv_path);
	csv = fopen(csv_path, "a");   /* 追加，保留历史 */
	if (!csv)
		perror("fopen csv");

	/* 单客户端循环（L0）：接受一个，处理到断开，再接受下一个 */
	while (!g_stop) {
		struct sockaddr_in peer;
		socklen_t plen = sizeof(peer);

		conn_fd = accept(listen_fd, (struct sockaddr *)&peer, &plen);
		if (conn_fd < 0) {
			if (errno == EINTR)
				continue;
			perror("accept");
			break;
		}
		printf("server: 客户端 %s:%d 已连接\n",
		       inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));

		/* 处理该连接的数据流 */
		frame_buf_len = 0;   /* 每个新连接重置帧缓冲 */
		while (!g_stop) {
			ssize_t r = recv(conn_fd, rbuf, sizeof(rbuf), 0);
			size_t used;
			size_t frame_len;

			if (r < 0) {
				if (errno == EINTR)
					continue;
				perror("recv");
				break;
			}
			if (r == 0) {
				printf("server: 客户端断开\n");
				break;
			}

			/*
			 * 把新收的数据追加到持久帧缓冲，再从缓冲里抽完整帧。
			 * 这样跨 recv 的半帧不会丢（TCP 字节流可能把一帧拆成
			 * 多次 recv，或一次 recv 塞进好几帧）。
			 */
			if (frame_buf_len + (size_t)r > sizeof(frame_buf)) {
				/* 缓冲满（异常：应远达不到），丢弃最旧，避免越界 */
				fprintf(stderr, "server: 帧缓冲溢出，重置\n");
				frame_buf_len = 0;
			}
			memcpy(frame_buf + frame_buf_len, rbuf, (size_t)r);
			frame_buf_len += (size_t)r;

			/* 循环抽取完整帧，抽完把剩余字节前移 */
			used = extract_frame(frame_buf, frame_buf_len, frame, &frame_len);
			while (used > 0) {
				if (frame_len > 0)
					handle_frame(frame, frame_len, csv);
				/* 移除已消费的 used 字节（含跳过脏字节的情况） */
				memmove(frame_buf, frame_buf + used, frame_buf_len - used);
				frame_buf_len -= used;
				used = extract_frame(frame_buf, frame_buf_len,
						     frame, &frame_len);
			}
		}

		close(conn_fd);
	}

	if (csv)
		fclose(csv);
	close(listen_fd);
	return 0;
}
