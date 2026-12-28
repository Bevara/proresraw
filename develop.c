/*
 * From the samples of a sensor to a picture: white balance, interpolation of the
 * two colours that each place lacks (H. S. Malvar, L. He and R. Cutler,
 * "High-quality linear interpolation for demosaicing of Bayer-patterned color
 * images", 2004), colours of the camera to those of BT.709, and its curve.
 *
 * Copyright (c) 2026 Bevara Technologies, LLC
 *
 * This library is free software; you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation; either version 2.1 of the License, or (at your option) any
 * later version. It comes without any warranty. See the file LICENCE.
 */
#include "prores_raw.h"

#include <math.h>
#include <stdlib.h>

#define PAD 4 /* at both ends of the rows: the filter looks two places away */
#define STEPS 16384

static int margins_ok(const PrrInfo *info)
{
	return info->left + info->right + 2 <= info->width && info->top + info->bottom + 2 <= info->height;
}

void prr_size(const PrrInfo *info, int *width, int *height)
{
	int ok = margins_ok(info);
	*width = (info->width - (ok ? info->left + info->right : 0) + 1) & ~1;
	*height = (info->height - (ok ? info->top + info->bottom : 0) + 1) & ~1;
}

/* Of a row of the sensor, between 0 and 1, with its white balance */
static void load(const PrrInfo *info, const uint16_t *in, int odd, float *out)
{
	float scale = 1.f / (info->white > info->black ? info->white - info->black : 65535);
	float red = info->wb_red > 0 ? info->wb_red : 1, blue = info->wb_blue > 0 ? info->wb_blue : 1;
	float k[2] = {odd ? scale : scale * red, odd ? scale * blue : scale};
	int x, w = info->width;

	for (x = 0; x < w; x++)
	{
		float v = (in[x] - (float)info->black) * k[x & 1];
		/* where the sensor is full, white stays white */
		out[x] = v < 0 ? 0 : v > 1 ? 1 : v;
	}
	/* mirrored around the last place, which keeps the colours in order */
	for (x = 1; x <= PAD; x++)
	{
		out[-x] = out[x < w ? x : x & 1];
		out[w - 1 + x] = out[w - 1 - x >= 0 ? w - 1 - x : (w - 1 + x) & 1];
	}
}

/* `a` to `e`: five rows, `c` being the one to fill */
static void interpolate(const float *a, const float *b, const float *c, const float *d, const float *e, int odd, int w, float *red, float *green, float *blue)
{
	/* the colour of the row, and the other one */
	float *own = odd ? blue : red, *other = odd ? red : blue;
	int x, first = odd; /* where the colour of the row is */

	for (x = first; x < w; x += 2)
	{
		float far = a[x] + e[x] + c[x - 2] + c[x + 2], corners = b[x - 1] + b[x + 1] + d[x - 1] + d[x + 1];
		own[x] = c[x];
		green[x] = (4 * c[x] - far + 2 * (b[x] + d[x] + c[x - 1] + c[x + 1])) * (1 / 8.f);
		other[x] = (6 * c[x] - 1.5f * far + 2 * corners) * (1 / 8.f);
	}
	for (x = !first; x < w; x += 2)
	{
		float corners = b[x - 1] + b[x + 1] + d[x - 1] + d[x + 1], rows = a[x] + e[x], sides = c[x - 2] + c[x + 2];
		green[x] = c[x];
		own[x] = (5 * c[x] - corners - sides + 0.5f * rows + 4 * (c[x - 1] + c[x + 1])) * (1 / 8.f);
		other[x] = (5 * c[x] - corners - rows + 0.5f * sides + 4 * (b[x] + d[x])) * (1 / 8.f);
	}
}

static inline int step(float v)
{
	return !(v > 0) ? 0 : v >= 1 ? STEPS : (int)(v * STEPS + 0.5f);
}

static inline uint8_t byte(float v)
{
	return (uint8_t)(v + 0.5f); /* never out of range: the curve is not */
}

int prr_develop(const PrrInfo *info, const uint16_t *samples, uint8_t *yuv)
{
	/* CIE XYZ to BT.709, both of white D65 */
	static const float xyz[9] = {3.2409699f, -1.5373832f, -0.4986108f, -0.9692436f, 1.8759675f, 0.0415551f, 0.0556301f, -0.2039770f, 1.0569715f};
	int w = info->width, h = info->height, ok = margins_ok(info), left = ok ? info->left : 0, top = ok ? info->top : 0;
	int width, height, x, y, i, j, stride = (w + 15) & ~15, known = 0;
	size_t line = (size_t)w + 2 * PAD;
	float *memory, *rows[5], *rgb[2][3], *curve, m[9], gain = info->gain > 0 ? info->gain : 1;
	uint8_t *luma = yuv, *cb, *cr;

	prr_size(info, &width, &height);
	cb = yuv + (size_t)width * height;
	cr = cb + (size_t)width * height / 4;
	memory = malloc((line * 11 + STEPS + 1) * sizeof(float));
	if (!memory)
		return PRR_ERR_MEMORY;
	for (i = 0; i < 5; i++)
		rows[i] = memory + line * i + PAD;
	for (i = 0; i < 6; i++)
		rgb[i / 3][i % 3] = memory + line * (5 + i);
	curve = memory + line * 11;
	for (i = 0; i <= STEPS; i++)
	{
		float v = (float)i / STEPS;
		curve[i] = v < 0.018f ? 4.5f * v : 1.099f * powf(v, 0.45f) - 0.099f;
	}
	for (i = 0; i < 9; i++)
		known |= info->matrix[i] != 0;
	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++)
			m[i * 3 + j] = gain * (known ? xyz[i * 3] * info->matrix[j] + xyz[i * 3 + 1] * info->matrix[3 + j] + xyz[i * 3 + 2] * info->matrix[6 + j] : i == j);

#define ROW(n) ((n) < 0 ? -(n) : (n) >= h ? (h > 2 ? 2 * h - 2 - (n) : (n) & 1) : (n))
	for (i = 0; i < 4; i++)
	{
		int n = top - 2 + i, from = ROW(n);
		if (from >= h)
			from = n & 1;
		load(info, samples + (size_t)from * stride, from & 1, rows[i + 1]);
	}
	for (y = 0; y < height; y++)
	{
		float *oldest = rows[0], **now = rgb[y & 1];
		int at = top + y, from = ROW(at + 2);
		for (i = 0; i < 4; i++)
			rows[i] = rows[i + 1];
		rows[4] = oldest;
		if (from < 0)
			from = at & 1;
		load(info, samples + (size_t)from * stride, from & 1, rows[4]);
		interpolate(rows[0], rows[1], rows[2], rows[3], rows[4], at & 1, w, now[0], now[1], now[2]);
		for (x = 0; x < width; x++)
		{
			int n = left + x < w ? left + x : w - 1;
			float r = now[0][n], g = now[1][n], b = now[2][n];
			float r2 = curve[step(m[0] * r + m[1] * g + m[2] * b)];
			float g2 = curve[step(m[3] * r + m[4] * g + m[5] * b)];
			float b2 = curve[step(m[6] * r + m[7] * g + m[8] * b)];
			*luma++ = byte(16 + 219 * (0.2126f * r2 + 0.7152f * g2 + 0.0722f * b2));
			/* the colour, for the four places; `now` is not read again */
			rgb[y & 1][0][x] = r2;
			rgb[y & 1][1][x] = g2;
			rgb[y & 1][2][x] = b2;
		}
		if (!(y & 1))
			continue;
		for (x = 0; x < width; x += 2)
		{
			float c[3], l;
			for (i = 0; i < 3; i++)
				c[i] = 0.25f * (rgb[0][i][x] + rgb[0][i][x + 1] + rgb[1][i][x] + rgb[1][i][x + 1]);
			l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
			*cb++ = byte(128 + 224 * (c[2] - l) / 1.8556f);
			*cr++ = byte(128 + 224 * (c[0] - l) / 1.5748f);
		}
	}
	free(memory);
	return 0;
}
