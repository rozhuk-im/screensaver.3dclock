/*
 *  Copyright (C) 2002-2020 Naezzhy Petr(Наезжий Пётр) <petn@mail.ru>
 *  Copyright (C) 2020-2026 Rozhuk Ivan <rozhuk.im@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause
 *  See LICENSE.md for more information.
 */

/*
 *  Software renderer used to generate the add-on metadata images:
 *  icon.png, fanart.png and screenshot-01.png. Renders the same scene as
 *  the add-on (flame field, three time cubes and spheres) using the CPU
 *  part of the add-on, see src/cpu.h.
 *
 *  Usage: make_preview <font.ttf> <output-dir>
 */

#include "../src/cpu.h"

#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

typedef struct canvas_s {
	uint32_t width;
	uint32_t height;
	std::vector<uint8_t> rgba; /* width * height * 4 */
} canvas_t;

static char outdir[1024];

static void canvas_init(canvas_t *cv, uint32_t width, uint32_t height);
static void canvas_fill(canvas_t *cv, const color_t &color);
static void canvas_blend(canvas_t *cv, uint32_t x, uint32_t y, const color_t &color,
    bool additive);
static void canvas_paste_face(canvas_t *cv, cpu_ctx_t *ctx, uint32_t value,
    uint32_t x, uint32_t y, uint32_t size, bool additive);
static void canvas_paste_flame(canvas_t *cv, cpu_ctx_t *ctx, uint32_t x0, uint32_t y0,
    uint32_t w, uint32_t h, float alpha);
static void canvas_draw_sphere(canvas_t *cv, uint32_t cx, uint32_t cy, uint32_t r);
static void png_put_u32(uint8_t *p, uint32_t v);
static void png_append_chunk(std::vector<uint8_t> &out, const char *type,
    const uint8_t *data, size_t size);
static int png_write(const char *path, uint32_t width, uint32_t height,
    const uint8_t *rgba);

int
main(int argc, char **argv) {
	canvas_t cv;
	cpu_ctx_t ctx;
	char path[1200];

	if (argc < 3) {
		fprintf(stderr, "Usage: %s <font.ttf> <output-dir>\n", argv[0]);
		return (EXIT_FAILURE);
	}

	ctx = cpu_ctx_t{};
	cpu_init(&ctx);

	if (!cpu_glyphs_collect(&ctx, argv[1])) {
		fprintf(stderr, "%s: failed to load font '%s'\n", argv[0], argv[1]);
		return (EXIT_FAILURE);
	}

	snprintf(outdir, sizeof(outdir), "%s", argv[2]);

	/* Let the flame grow for a while, same field as the add-on uses */
	for (size_t i = 0; i < 256; i ++) {
		cpu_flame_update(&ctx);
	}

	/* icon.png - one cube face with digits */
	canvas_init(&cv, 256, 256);
	canvas_fill(&cv, colorBackground);
	canvas_paste_face(&cv, &ctx, 12, 0, 0, 256, false);
	snprintf(path, sizeof(path), "%s/icon.png", outdir);
	if (0 != png_write(path, cv.width, cv.height, cv.rgba.data()))
		return (EXIT_FAILURE);

	/* screenshot-01.png - full scene */
	canvas_init(&cv, 1024, 576);
	canvas_fill(&cv, colorBackground);
	canvas_paste_flame(&cv, &ctx, 0, 0, 1024, 576, 0.35f);
	{
		const uint32_t sz = 148;
		const uint32_t gap = 60;
		uint32_t x;
		const uint32_t y = (576 / 2) - (sz / 2) - 40;
		const uint32_t vals[3] = { 10, 45, 30 };

		x = (1024 / 2) - ((sz * 3 + gap * 2) / 2);
		for (size_t i = 0; i < 3; i ++) {
			canvas_paste_face(&cv, &ctx, vals[i], x, y, sz, false);
			x += sz + gap;
		}
		/* Spheres between cubes, colors from the original scene */
		canvas_draw_sphere(&cv, (1024 / 2) - 30, (576 / 2) + 60, 16);
		canvas_draw_sphere(&cv, (1024 / 2) + 30, (576 / 2) + 44, 16);
	}
	snprintf(path, sizeof(path), "%s/screenshot-01.png", outdir);
	if (0 != png_write(path, cv.width, cv.height, cv.rgba.data()))
		return (EXIT_FAILURE);

	/* fanart.png - same scene, wide */
	canvas_init(&cv, 1280, 720);
	canvas_fill(&cv, colorBackground);
	canvas_paste_flame(&cv, &ctx, 0, 0, 1280, 720, 0.35f);
	{
		const uint32_t sz = 200;
		const uint32_t gap = 70;
		uint32_t x;
		const uint32_t y = (720 / 2) - (sz / 2) - 40;
		const uint32_t vals[3] = { 10, 45, 30 };

		x = (1280 / 2) - ((sz * 3 + gap * 2) / 2);
		for (size_t i = 0; i < 3; i ++) {
			canvas_paste_face(&cv, &ctx, vals[i], x, y, sz, false);
			x += sz + gap;
		}
		canvas_draw_sphere(&cv, (1280 / 2) - 40, (720 / 2) + 80, 22);
		canvas_draw_sphere(&cv, (1280 / 2) + 40, (720 / 2) + 56, 22);
	}
	snprintf(path, sizeof(path), "%s/fanart.png", outdir);
	if (0 != png_write(path, cv.width, cv.height, cv.rgba.data()))
		return (EXIT_FAILURE);

	printf("OK\n");
	return (EXIT_SUCCESS);
}

////////////////////////////////////////////////////////////////////////////

static void
canvas_init(canvas_t *cv, uint32_t width, uint32_t height) {

	cv->width = width;
	cv->height = height;
	cv->rgba.assign((size_t)width * height * 4, 0x00);
}

static inline uint8_t
f_to_u8(float v) {

	if (v < 0.0f)
		v = 0.0f;
	else if (v > 1.0f)
		v = 1.0f;

	return ((uint8_t)(v * 255.0f + 0.5f));
}

static void
canvas_fill(canvas_t *cv, const color_t &color) {

	for (uint32_t y = 0; y < cv->height; y ++) {
		for (uint32_t x = 0; x < cv->width; x ++) {
			canvas_blend(cv, x, y, color, false);
		}
	}
}

/* source-over or additive blend of a solid color */
static void
canvas_blend(canvas_t *cv, uint32_t x, uint32_t y, const color_t &color, bool additive) {
	uint8_t *d;
	float a, da, oa;

	if (x >= cv->width || y >= cv->height)
		return;

	d = &cv->rgba[((size_t)y * cv->width + x) * 4];

	if (additive) {
		a = color.a;
		d[0] = f_to_u8(fminf(1.0f, (d[0] / 255.0f) + color.r * a));
		d[1] = f_to_u8(fminf(1.0f, (d[1] / 255.0f) + color.g * a));
		d[2] = f_to_u8(fminf(1.0f, (d[2] / 255.0f) + color.b * a));
		d[3] = 255;
		return;
	}

	a = color.a;
	da = d[3] / 255.0f;
	oa = a + da * (1.0f - a);
	if (oa <= 0.0f) {
		d[0] = d[1] = d[2] = d[3] = 0;
		return;
	}
	d[0] = f_to_u8((color.r * a + (d[0] / 255.0f) * da * (1.0f - a)) / oa);
	d[1] = f_to_u8((color.g * a + (d[1] / 255.0f) * da * (1.0f - a)) / oa);
	d[2] = f_to_u8((color.b * a + (d[2] / 255.0f) * da * (1.0f - a)) / oa);
	d[3] = f_to_u8(oa);
}

/* Paste cube face texture composed by cpu_face_compose(), nearest neighbor scale */
static void
canvas_paste_face(canvas_t *cv, cpu_ctx_t *ctx, uint32_t value,
    uint32_t x, uint32_t y, uint32_t size, bool additive) {
	const uint8_t *face;
	float scale;

	(void)cpu_face_compose(ctx, value);
	face = ctx->faceBuf.data();
	scale = (float)size / (float)BITMAP_WIDTH;

	for (uint32_t dy = 0; dy < size; dy ++) {
		for (uint32_t dx = 0; dx < size; dx ++) {
			const uint32_t sx = (uint32_t)((float)dx / scale);
			/* faceBuf row 0 is the bottom row, canvas y is top-down */
			const uint32_t sy = (uint32_t)((float)dy / scale);
			const uint8_t *s;
			color_t c;
			const uint32_t py = y + (size - 1 - dy); /* y-up face to y-down canvas */

			if (sx >= BITMAP_WIDTH || sy >= BITMAP_HEIGHT || py >= cv->height)
				continue;
			s = &face[((size_t)sy * BITMAP_WIDTH + sx) * 4];
			c.r = s[0] / 255.0f;
			c.g = s[1] / 255.0f;
			c.b = s[2] / 255.0f;
			c.a = s[3] / 255.0f;
			if (c.a <= 0.0f)
				continue;
			canvas_blend(cv, x + dx, py, c, additive);
		}
	}
}

/* Flame field mapped onto rect, additive like GL_SRC_ALPHA/GL_ONE of the original */
static void
canvas_paste_flame(canvas_t *cv, cpu_ctx_t *ctx, uint32_t x0, uint32_t y0,
    uint32_t w, uint32_t h, float alpha) {

	for (uint32_t dy = 0; dy < h; dy ++) {
		for (uint32_t dx = 0; dx < w; dx ++) {
			const uint32_t sx = (uint32_t)(((float)dx + 0.5f) / (float)w * FLAME_WIDTH);
			/* bottom of the canvas gets the field rows near j = 0 */
			const uint32_t sy = (uint32_t)(((float)dy + 0.5f) / (float)h * FLAME_HEIGHT);
			const rgb_t *s;
			color_t c;
			const uint32_t py = y0 + (h - 1 - dy);

			if (sx >= FLAME_WIDTH || sy >= FLAME_HEIGHT || py >= cv->height)
				continue;
			s = &((const rgb_t *)ctx->flameBuf.data())[sx * FLAME_HEIGHT + sy];
			c.r = s->r / 255.0f;
			c.g = s->g / 255.0f;
			c.b = s->b / 255.0f;
			c.a = alpha;
			canvas_blend(cv, x0 + dx, py, c, true);
		}
	}
}

/* Shaded disk, rough replacement of gluSphere() */
static void
canvas_draw_sphere(canvas_t *cv, uint32_t cx, uint32_t cy, uint32_t r) {

	for (uint32_t dy = 0; dy <= r * 2; dy ++) {
		for (uint32_t dx = 0; dx <= r * 2; dx ++) {
			const float fx = (float)dx - (float)r;
			const float fy = (float)dy - (float)r;
			const float d2 = fx * fx + fy * fy;
			color_t c;
			float ndl;

			if (d2 > (float)(r * r))
				continue;
			/* z up to the sphere surface, light from the camera (0, 0, 1) */
			ndl = sqrtf(1.0f - d2 / (float)(r * r));
			c.r = colorSphere.r;
			c.g = colorSphere.g;
			c.b = colorSphere.b;
			c.a = 1.0f;
			/* ambient + diffuse, same constants as the scene shader */
			c.r *= lightGlobalAmbient[0] + light0Ambient[0] + light0Diffuse[0] * ndl;
			c.g *= lightGlobalAmbient[1] + light0Ambient[1] + light0Diffuse[1] * ndl;
			c.b *= lightGlobalAmbient[2] + light0Ambient[2] + light0Diffuse[2] * ndl;
			canvas_blend(cv, cx + dx, cy + dy, c, false);
		}
	}
}

////////////////////////////////////////////////////////////////////////////
// Minimal PNG writer: rows stored without filters, IDAT compressed with zlib

static void
png_put_u32(uint8_t *p, uint32_t v) {

	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}
static void
png_append_chunk(std::vector<uint8_t> &out, const char *type,
    const uint8_t *data, size_t size) {
	uint8_t lenbuf[4];
	size_t cstart;

	png_put_u32(lenbuf, (uint32_t)size);
	for (size_t i = 0; i < 4; i ++)
		out.push_back(lenbuf[i]);
	cstart = out.size();
	for (size_t i = 0; i < 4; i ++)
		out.push_back((uint8_t)type[i]);
	for (size_t i = 0; i < size; i ++)
		out.push_back(data[i]);
	png_put_u32(lenbuf, crc32(0, &out[cstart], out.size() - cstart));
	for (size_t i = 0; i < 4; i ++)
		out.push_back(lenbuf[i]);
}
static int
png_write(const char *path, uint32_t width, uint32_t height, const uint8_t *rgba) {
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	std::vector<uint8_t> out;
	std::vector<uint8_t> raw;
	std::vector<uint8_t> idat;
	uint8_t ihdr[13];
	uLongf destLen;
	int ret;

	/* raw data: each row prefixed with filter byte 0 */
	for (uint32_t y = 0; y < height; y ++) {
		raw.push_back(0x00);
		for (uint32_t x = 0; x < width; x ++) {
			const uint8_t *p = &rgba[((size_t)y * width + x) * 4];
			raw.push_back(p[0]); raw.push_back(p[1]);
			raw.push_back(p[2]); raw.push_back(p[3]);
		}
	}

	destLen = compressBound((uLong)raw.size());
	idat.resize(destLen);
	ret = compress(&idat[0], &destLen, &raw[0], (uLong)raw.size());
	if (ret != Z_OK) {
		fprintf(stderr, "png_write: compress() failed: %d\n", ret);
		return (-1);
	}
	idat.resize(destLen);

	out.insert(out.end(), sig, sig + 8);

	/* IHDR */
	png_put_u32(ihdr + 0, width);
	png_put_u32(ihdr + 4, height);
	ihdr[8] = 8;  /* bit depth */
	ihdr[9] = 6;  /* RGBA */
	ihdr[10] = 0; /* filter */
	ihdr[11] = 0; /* interlace */
	ihdr[12] = 0;
	png_append_chunk(out, "IHDR", ihdr, sizeof(ihdr));
	png_append_chunk(out, "IDAT", &idat[0], idat.size());
	png_append_chunk(out, "IEND", nullptr, 0);

	FILE *f = fopen(path, "wb");
	if (nullptr == f) {
		fprintf(stderr, "png_write: fopen('%s') failed\n", path);
		return (-1);
	}
	fwrite(&out[0], 1, out.size(), f);
	fclose(f);

	return (0);
}
