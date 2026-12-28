/*
 * Apple ProRes RAW, after libavcodec/prores_raw.c, proresdsp.c, proresdata.c and
 * simple_idct_template.c of FFmpeg.
 *
 * Copyright (c) 2023-2025 Paul B Mahol
 * Copyright (c) 2025 Lynne
 * Copyright (c) 2010-2011 Maxim Poliakovski, Elvis Presley
 * Copyright (c) 2001 Michael Niedermayer
 * Copyright (c) 2026 Bevara Technologies, LLC
 *
 * This library is free software; you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation; either version 2.1 of the License, or (at your option) any
 * later version. It comes without any warranty. See the file LICENCE.
 */
#include "prores_raw.h"

#include <string.h>

typedef struct
{
	const uint8_t *data;
	size_t size, at; /* at: in bits */
} Bits;

static uint32_t be16(const uint8_t *p)
{
	return (p[0] << 8) | p[1];
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static float be_float(const uint8_t *p)
{
	union { uint32_t i; float f; } v;
	v.i = be32(p);
	return v.f - v.f == 0 ? v.f : 0; /* neither infinite nor undefined */
}

int prr_info(const uint8_t *data, size_t size, PrrInfo *info)
{
	static const uint16_t powers[8] = {0, 512, 1024, 2048, 4096, 8192, 16384, 32768};
	uint8_t fields[256];
	const uint8_t *p = fields;
	int i, flags, header;

	if (size < 8 + 62 || size > 0x7FFFFFFF || be32(data + 4) != 0x70727266 /* prrf */)
		return PRR_ERR_VARIANT;
	header = be16(data + 8);
	if (header < 62 || (size_t)header > size - 8)
		return PRR_ERR_DATA;
	/* what a short header does not have is zero */
	memset(fields, 0, sizeof(fields));
	memcpy(fields, data + 10, header - 2 < 256 ? header - 2 : 256);
	/* a version, and a maker */
	if (p[1] > 1)
		return PRR_ERR_VARIANT;
	info->width = be16(p + 6);
	info->height = be16(p + 8);
	if (!info->width || !info->height || (info->width & 1) || (info->height & 1))
		return PRR_ERR_DATA;
	info->left = p[10];
	info->right = p[11];
	info->top = p[12];
	info->bottom = p[13];
	/* the only arrangement of the colours that is known */
	if (be16(p + 14) & 3)
		return PRR_ERR_VARIANT;
	info->black = 0x100;
	info->white = be16(p + 16) + 0x100;
	info->wb_red = be_float(p + 18);
	info->wb_blue = be_float(p + 22);
	for (i = 0; i < 9; i++)
		info->matrix[i] = be_float(p + 26 + i * 4);
	info->gain = be_float(p + 62);
	flags = be16(p + 68);
	p += 70;
	info->tile_shift = (flags >> 1) & 7;
	if (info->tile_shift > 4)
		return PRR_ERR_DATA;
	memset(info->qmat, 1, sizeof(info->qmat));
	if (flags & 1)
	{
		memcpy(info->qmat, p, 64);
		p += 64;
	}
	memcpy(info->curve, powers, sizeof(powers));
	if (flags & 0x10)
	{
		for (i = 0; i < 8; i++)
			info->curve[i] = be16(p + i * 2);
	}
	info->tiles_at = 8 + header;
	return 0;
}

/* The next 32 bits, zeros past the end */
static uint32_t peek(const Bits *b)
{
	size_t i = b->at >> 3;
	uint64_t v = 0;
	int n;
	if (i + 5 <= b->size)
		v = ((uint64_t)be32(b->data + i) << 8) | b->data[i + 4];
	else
		for (n = 0; n < 5; n++)
			v = (v << 8) | (i + n < b->size ? b->data[i + n] : 0);
	return (uint32_t)(v >> (8 - (b->at & 7)));
}

/* A number, coded as `book` says; negative at the end of the data */
static inline int number(Bits *b, int book)
{
	int most = book >> 8, rice = book & 15, exp = (book >> 4) & 15, zeros, len;
	uint32_t v = peek(b);

	if (!v)
		return -1;
	if (v & 0x80000000)
	{
		b->at += 1 + rice;
		return (v & 0x7FFFFFFF) >> (31 - rice);
	}
	zeros = __builtin_clz(v);
	if (zeros <= most)
	{
		b->at += 1 + rice + zeros;
		return (zeros << rice) + (((v << (zeros + 1)) >> 1) >> (31 - rice));
	}
	len = exp + zeros * 2 - most;
	if (len > 32)
		return -1;
	b->at += len;
	return (int)((v >> (32 - len)) + ((uint32_t)(most + 1) << rice) - (1u << exp));
}

static inline int sign_bit(Bits *b)
{
	size_t i = b->at >> 3;
	int bit = i < b->size ? (b->data[i] >> (7 - (b->at & 7))) & 1 : 0;
	b->at++;
	return -bit;
}

static const uint8_t dc_books[13] = {
	0x10, 0x21, 0x32, 0x33, 0x33, 0x33, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x76};

/* By the last value, up to 94 */
static inline int ac_book(int v)
{
	static const uint16_t first[42] = {
		0x000, 0x211, 0x111, 0x111, 0x222, 0x222, 0x222, 0x122, 0x122, 0x122, 0x233, 0x233, 0x233, 0x233,
		0x233, 0x233, 0x233, 0x233, 0x133, 0x133, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244,
		0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244, 0x244};
	return v < 42 ? first[v] : v < 94 ? 0x355 : 0x166;
}

static const uint16_t run_books[28] = {
	0x200, 0x100, 0x000, 0x000, 0x211, 0x211, 0x111, 0x111, 0x011, 0x011, 0x021, 0x021, 0x222, 0x022,
	0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x022, 0x032, 0x032, 0x044};

static const uint16_t length_books[15] = {
	0x100, 0x111, 0x222, 0x222, 0x122, 0x122, 0x433, 0x433, 0x233, 0x233, 0x233, 0x233, 0x233, 0x233, 0x033};

static const uint8_t scan[64] = {
	0, 8, 1, 9, 16, 24, 17, 25, 2, 10, 3, 11, 18, 26, 19, 27,
	32, 40, 33, 34, 41, 48, 56, 49, 42, 35, 43, 50, 57, 58, 51, 59,
	4, 12, 5, 6, 13, 20, 28, 21, 14, 7, 15, 22, 29, 36, 44, 37,
	30, 23, 31, 38, 45, 52, 60, 53, 46, 39, 47, 54, 61, 62, 55, 63};

static void coefficients(Bits *b, int32_t *block, int shift)
{
	int n, blocks = 1 << shift, end = blocks * 64;
	int dc, last, add, sign = 0, count, ac, book = 0x31, run_book = 0, length_book = 0x42;

	dc = number(b, 700);
	if (dc < 0)
		return;
	block[0] = last = (dc >> 1) ^ -(dc & 1);
	for (n = 1; n < blocks; n++)
	{
		int half = (dc + 1) >> 1;
		dc = number(b, (n & 15) == 1 ? 100 : dc_books[half < 12 ? half : 12]);
		if (dc < 0)
			return;
		sign ^= dc & 1;
		half = (dc + 1) >> 1;
		add = sign ? -half : half;
		sign = add < 0;
		last = (int)((unsigned)last + add);
		block[n * 64] = last;
	}

	for (n = blocks; n < end;)
	{
		count = number(b, length_book);
		if (count < 0)
			return;
		while (count--)
		{
			ac = number(b, book);
			if (ac < 0)
				return;
			book = ac_book(ac);
			sign = sign_bit(b);
			block[scan[n >> shift] + ((n & (blocks - 1)) << 6)] = (int)((unsigned)(ac + 1) ^ sign) - sign;
			if (++n == end)
				return;
		}
		count = number(b, run_book);
		if (count < 0 || count >= end)
			return;
		run_book = run_books[count < 27 ? count : 27];
		n += count + 1;
		if (n >= end)
			return;
		ac = number(b, book);
		if (ac < 0)
			return;
		book = ac_book(ac);
		length_book = length_books[ac < 14 ? ac : 14];
		sign = sign_bit(b);
		block[scan[n >> shift] + ((n & (blocks - 1)) << 6)] = (int)((unsigned)(ac + 1) ^ sign) - sign;
		n++;
	}
}

#define W1 22725u
#define W2 21407u
#define W3 19265u
#define W4 16384u
#define W5 12873u
#define W6 8867u
#define W7 4520u

/* Eight transforms at once, on the columns: `in` and `out` are apart */
static void columns(const int32_t *in, int32_t *out, int shift, uint32_t round)
{
	int i;
	for (i = 0; i < 8; i++)
	{
		uint32_t c0 = in[i], c1 = in[8 + i], c2 = in[16 + i], c3 = in[24 + i];
		uint32_t c4 = in[32 + i], c5 = in[40 + i], c6 = in[48 + i], c7 = in[56 + i];
		uint32_t e = W4 * c0 + round, f = W4 * c4;
		uint32_t a0 = e + f + W2 * c2 + W6 * c6, a1 = e - f + W6 * c2 - W2 * c6;
		uint32_t a2 = e - f - W6 * c2 + W2 * c6, a3 = e + f - W2 * c2 - W6 * c6;
		uint32_t b0 = W1 * c1 + W3 * c3 + W5 * c5 + W7 * c7;
		uint32_t b1 = W3 * c1 - W7 * c3 - W1 * c5 - W5 * c7;
		uint32_t b2 = W5 * c1 - W1 * c3 + W7 * c5 + W3 * c7;
		uint32_t b3 = W7 * c1 - W5 * c3 + W3 * c5 - W1 * c7;
		out[i] = (int32_t)(a0 + b0) >> shift;
		out[8 + i] = (int32_t)(a1 + b1) >> shift;
		out[16 + i] = (int32_t)(a2 + b2) >> shift;
		out[24 + i] = (int32_t)(a3 + b3) >> shift;
		out[32 + i] = (int32_t)(a3 - b3) >> shift;
		out[40 + i] = (int32_t)(a2 - b2) >> shift;
		out[48 + i] = (int32_t)(a1 - b1) >> shift;
		out[56 + i] = (int32_t)(a0 - b0) >> shift;
	}
}

static void put_block(const int32_t *block, const int16_t *qmat, const uint16_t *curve, uint16_t *out, size_t stride)
{
	int32_t a[64], b[64];
	int x, y;

	/* on its side, for the rows to be columns */
	for (y = 0; y < 8; y++)
		for (x = 0; x < 8; x++)
		{
			int32_t v = (int32_t)((uint32_t)block[y * 8 + x] * (uint32_t)(int32_t)qmat[y * 8 + x]);
			a[x * 8 + y] = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
		}
	columns(a, b, 13, 1 << 12);
	for (y = 0; y < 8; y++)
		for (x = 0; x < 8; x++)
			a[y * 8 + x] = b[x * 8 + y];
	columns(a, b, 15, 1 << 14);
	for (y = 0; y < 8; y++, out += stride)
		for (x = 0; x < 8; x++)
		{
			int32_t v = b[y * 8 + x];
			uint32_t u = v < -32768 ? 0 : v > 32767 ? 65535 : (uint32_t)(v + 32768), part = u >> 13;
			uint32_t from = curve[part], to = part < 7 ? curve[part + 1] : 0;
			u = (from * 8192 + ((to - from) & 0xFFFF) * (u & 0x1FFF) + 4096) >> 13;
			out[x * 2] = u > 65535 ? 65535 : u;
		}
}

static int tile(const PrrInfo *info, const uint8_t *data, size_t size, int shift, uint16_t *out, size_t stride)
{
	/* red, the two greens and blue, in the order of the file */
	static const uint8_t order[4] = {2, 1, 3, 0};
	int32_t block[64 * 16];
	int16_t qmat[64];
	size_t len[4], at;
	int i, n;

	if (size < 8)
		return PRR_ERR_DATA;
	at = data[0] >> 3;
	len[0] = be16(data + 2);
	len[1] = be16(data + 4);
	len[2] = be16(data + 6);
	if (at + len[0] + len[1] + len[2] > size)
		return PRR_ERR_DATA;
	len[3] = size - at - len[0] - len[1] - len[2];
	for (i = 0; i < 64; i++)
		qmat[i] = (int16_t)(info->qmat[i] * data[1]);
	for (i = 0; i < 4; at += len[i++])
	{
		uint16_t *to = out + (order[i] >> 1) * stride + (order[i] & 1);
		Bits b = {data + at, len[i], 0};
		memset(block, 0, sizeof(*block) * 64 << shift);
		coefficients(&b, block, shift);
		for (n = 0; n < 1 << shift; n++)
			put_block(block + n * 64, qmat, info->curve, to + n * 16, stride * 2);
	}
	return 0;
}

int prr_decode(const uint8_t *data, size_t size, const PrrInfo *info, uint16_t *out)
{
	int columns16 = (info->width + 15) >> 4, rows = (info->height + 15) >> 4, x, y, left, shift, err = 0;
	size_t stride = (size_t)columns16 * 16, at, sizes = info->tiles_at, count = 0;

	/* tiles of a power of two, the last ones smaller and smaller */
	for (left = columns16, shift = info->tile_shift; left; shift--)
		for (; left >= 1 << shift; left -= 1 << shift)
			count++;
	count *= rows;
	if (sizes > size || (size - sizes) / 2 < count)
		return PRR_ERR_DATA;
	at = sizes + count * 2;
	for (y = 0; y < rows; y++)
		for (x = 0, shift = info->tile_shift; x < columns16; shift--)
			for (; columns16 - x >= 1 << shift; x += 1 << shift, sizes += 2)
			{
				size_t len = be16(data + sizes);
				/* the sizes no longer tell where the next ones are */
				if (len > size - at)
					return PRR_ERR_DATA;
				if (tile(info, data + at, len, shift, out + (y * stride + x) * 16, stride))
					err = PRR_ERR_DATA;
				at += len;
			}
	return err;
}
