/* SPDX-License-Identifier: GPL-2.0 */
/**
 * @file tlv_proto.h
 * @brief collector 与 server 共享的 TLV 数据链路协议
 *
 * 本文件是用户态两个程序之间的 ABI 契约（collector 组帧、server 解析），
 * 只有一份实现，避免两端各写一份 CRC / 偏移量算错。
 *
 * @par 跨文件联动
 *   - user/collector/collector.c: 用 tlv_build() 组帧（经 make_temp_frame /
 *     make_hb_frame 封装），tlv_crc16() 计算校验。
 *   - server/server.c: 用 tlv_verify_crc()/tlv_get_len()/tlv_get_type()
 *     解析并校验收到的帧。
 *
 * @par 帧格式（小端）
 * @code
 *   ┌──────┬──────┬───────┬─────────┬──────────────┬──────────┐
 *   │ 0x55 │ 0xAA │ type  │ len(u16)│ payload      │ CRC16(u16)│
 *   └──────┴──────┴───────┴─────────┴──────────────┴──────────┘
 * @endcode
 *   CRC 多项式 0x1021（CCITT），覆盖 type + len + payload，不含帧头。
 *   len 是 payload 字节数，上限 TLV_MAX_PAYLOAD = 256（防 fuzz/溢出）。
 *
 * @par 本阶段（L0）消息类型
 *   - 0x01 HEARTBEAT : device_id(u32) + uptime_sec(u32)   payload 8 字节
 *   - 0x02 TEMP_DATA : timestamp(s64) + milli_c(s32)      payload 12 字节
 *
 * @note 为什么 CRC 覆盖 type+len+payload 而不含帧头: 帧头 0x55 0xAA 只用于
 *       字节流同步定位，属于链路层定界，不参与数据完整性校验；type/len/payload
 *       才是"有意义的数据"（ADR 里"协议复用"）。
 */

#ifndef _TLV_PROTO_H
#define _TLV_PROTO_H

#include <stdint.h>
#include <stddef.h>

/* ── 帧定界 ── */
#define TLV_SYNC0          0x55
#define TLV_SYNC1          0xAA
#define TLV_HEADER_SIZE    2   /* 0x55 0xAA */
#define TLV_META_SIZE      5   /* type(1) + len(2) + ... 见下面精确布局 */

/* 帧各段精确偏移（组帧/解析共用，避免魔数） */
#define TLV_TYPE_OFF       2
#define TLV_LEN_OFF        3
#define TLV_PAYLOAD_OFF    5

#define TLV_MAX_PAYLOAD    256
#define TLV_MAX_FRAME      (TLV_PAYLOAD_OFF + TLV_MAX_PAYLOAD + 2) /* +CRC16 */

/* ── 消息类型 ── */
enum tlv_type {
	TLV_TYPE_HEARTBEAT = 0x01,  /* 心跳: device_id + uptime_sec */
	TLV_TYPE_TEMP_DATA = 0x02,  /* 温度: timestamp + milli_c */
	/* 0x03 ACCEL_DATA / 0x10 WDT_STATUS / ... 留待 L1/L2 */
};

/* ── payload 结构体（小端序列化，用 memcpy 组帧不依赖编译器打包） ── */

/* HEARTBEAT: 8 字节，由 collector 的 make_hb_frame() 填充 */
struct tlv_heartbeat {
	uint32_t device_id;   /**< 设备 ID，collector 启动参数指定，默认 1 */
	uint32_t uptime_sec;  /**< 进程运行秒数，CLOCK_MONOTONIC */
};
#define TLV_HEARTBEAT_PAYLOAD_LEN  8

/**
 * TEMP_DATA: 12 字节。字段与内核 struct temp_reading（include/temp_reading.h）一一对应，
 * 由 collector 的 make_temp_frame() 从 struct temp_reading 转换而来。
 */
struct tlv_temp_data {
	int64_t  timestamp;   /**< 采样时刻（微秒），内核 ktime_get_boottime 打点 */
	int32_t  milli_c;     /**< 温度（毫摄氏度） */
};
#define TLV_TEMP_PAYLOAD_LEN      12

/**
 * @brief CCITT CRC16（多项式 0x1021，初始值 0x0000）。
 *
 * @param data 待计算数据首地址
 * @param len  字节数
 * @return 16 位 CRC 值。
 * @note 覆盖 type+len+payload（见文件头），collector 组帧与 server 校验共用。
 */
static inline uint16_t tlv_crc16(const uint8_t *data, size_t len)
{
	uint16_t crc = 0x0000;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= (uint16_t)data[i] << 8;
		for (b = 0; b < 8; b++) {
			if (crc & 0x8000)
				crc = (crc << 1) ^ 0x1021;
			else
				crc <<= 1;
		}
	}
	return crc;
}

/**
 * @brief 把 type + payload 组成一帧完整 TLV（含帧头 + CRC）。
 *
 * @param type    消息类型（enum tlv_type）
 * @param payload payload 首地址（可为 NULL，当 plen==0）
 * @param plen    payload 字节数（<= TLV_MAX_PAYLOAD）
 * @param out     输出缓冲（>= TLV_MAX_FRAME）
 * @param out_cap out 的容量（调用方传入，防溢出）
 * @return 帧总字节数；0 表示 plen 超限或 out_cap 不够。
 * @see user/collector/collector.c::make_temp_frame(), ::make_hb_frame() —— 组帧调用方。
 */
static inline size_t tlv_build(uint8_t type, const uint8_t *payload,
			       size_t plen, uint8_t *out, size_t out_cap)
{
	size_t frame_len = TLV_PAYLOAD_OFF + plen + 2; /* head+meta+payload+crc */
	uint16_t len_le, crc;

	if (plen > TLV_MAX_PAYLOAD || frame_len > out_cap)
		return 0;

	out[0] = TLV_SYNC0;
	out[1] = TLV_SYNC1;
	out[TLV_TYPE_OFF] = type;

	len_le = (uint16_t)plen;
	out[TLV_LEN_OFF]     = (uint8_t)(len_le & 0xff);
	out[TLV_LEN_OFF + 1] = (uint8_t)(len_le >> 8);

	if (plen)
		memcpy(&out[TLV_PAYLOAD_OFF], payload, plen);

	/* CRC 覆盖 type+len+payload，即 out[2 .. TLV_PAYLOAD_OFF+plen) */
	crc = tlv_crc16(&out[TLV_TYPE_OFF], 1 + 2 + plen);
	out[TLV_PAYLOAD_OFF + plen]     = (uint8_t)(crc & 0xff);
	out[TLV_PAYLOAD_OFF + plen + 1] = (uint8_t)(crc >> 8);

	return frame_len;
}

/**
 * @brief 从一帧里读出 len（小端）。
 *
 * @param frame 指向帧头
 * @return payload 长度（小端解析）。
 * @see server/server.c::extract_frame() —— 用本函数定帧边界。
 */
static inline uint16_t tlv_get_len(const uint8_t *frame)
{
	return (uint16_t)frame[TLV_LEN_OFF] |
	       ((uint16_t)frame[TLV_LEN_OFF + 1] << 8);
}

/**
 * @brief 从一帧里读出 type。
 *
 * @param frame 指向帧头
 * @return 消息类型（enum tlv_type）。
 * @see server/server.c::handle_frame() —— 用本函数分发消息。
 */
static inline uint8_t tlv_get_type(const uint8_t *frame)
{
	return frame[TLV_TYPE_OFF];
}

/**
 * @brief 校验一帧的 CRC。
 *
 * @param frame     指向帧头
 * @param frame_len 整帧长度
 * @return 1=通过，0=失败。
 * @note CRC 覆盖 type+len+payload。
 * @see server/server.c::handle_frame() —— 处理帧前先校验。
 */
static inline int tlv_verify_crc(const uint8_t *frame, size_t frame_len)
{
	uint16_t len, crc_calc, crc_rx;

	if (frame_len < TLV_PAYLOAD_OFF + 2)
		return 0;

	len = tlv_get_len(frame);
	if (TLV_PAYLOAD_OFF + len + 2 != frame_len)
		return 0;

	crc_calc = tlv_crc16(&frame[TLV_TYPE_OFF], 1 + 2 + len);
	crc_rx = (uint16_t)frame[TLV_PAYLOAD_OFF + len] |
		 ((uint16_t)frame[TLV_PAYLOAD_OFF + len + 1] << 8);

	return crc_calc == crc_rx;
}

#endif /* _TLV_PROTO_H */
