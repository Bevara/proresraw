/*
 * Apple ProRes RAW, after libavcodec/prores_raw.c of FFmpeg.
 *
 * Copyright (c) 2023-2025 Paul B Mahol
 * Copyright (c) 2025 Lynne
 * Copyright (c) 2026 Bevara Technologies, LLC
 *
 * This library is free software; you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation; either version 2.1 of the License, or (at your option) any
 * later version. It comes without any warranty. See the file LICENCE.
 */
#ifndef PRORES_RAW_H
#define PRORES_RAW_H

#include <stddef.h>
#include <stdint.h>

#define PRR_ERR_MEMORY -1
#define PRR_ERR_VARIANT -2 /* not a ProRes RAW frame, or one of an unknown kind */
#define PRR_ERR_DATA -3    /* damaged */

typedef struct
{
	int width, height;                      /* of the sensor's grid, even */
	int left, right, top, bottom;           /* what is not to be shown */
	int black, white;                       /* levels of the linear samples */
	float wb_red, wb_blue, gain;
	float matrix[9];                        /* camera to CIE XYZ, D65 */
	int tile_shift;
	int tiles_at;
	uint8_t qmat[64];
	uint16_t curve[8];
} PrrInfo;

/* Reads the header of a frame. */
int prr_info(const uint8_t *data, size_t size, PrrInfo *info);

/* Decodes a frame whose header is `info` into linear samples of 16 bits: red and green
 * on the even rows, green and blue on the others. `out` holds the width and the height
 * rounded up to 16. PRR_ERR_DATA when some tiles are damaged. */
int prr_decode(const uint8_t *data, size_t size, const PrrInfo *info, uint16_t *out);

/* From these samples to the picture: colours of BT.709, in Y'CbCr 4:2:0 on 8 bits,
 * without the margins. Its size is that of prr_size(). */
void prr_size(const PrrInfo *info, int *width, int *height);
int prr_develop(const PrrInfo *info, const uint16_t *samples, uint8_t *yuv);

#endif
