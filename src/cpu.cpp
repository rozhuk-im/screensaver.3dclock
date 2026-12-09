/*
 *  Copyright (C) 2002-2020 Naezzhy Petr(Наезжий Пётр) <petn@mail.ru>
 *  Copyright (C) 2020-2026 Rozhuk Ivan <rozhuk.im@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause
 *  See LICENSE.md for more information.
 */

#include "cpu.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <cmath>
#include <cstring>

#ifndef M_PI
#define M_PI			3.14159265358979323846
#endif

static void raster_point(cpu_ctx_t *ctx, uint8_t *buf, int x, int y,
    const color_t &color, bool blend);
static void raster_rect(cpu_ctx_t *ctx, uint8_t *buf, int x0, int y0, int x1, int y1,
    const color_t &color, bool blend);
static void raster_triangle(cpu_ctx_t *ctx, uint8_t *buf, const float *p0, const float *p1,
    const float *p2, const color_t &color, bool blend);
static void raster_line(cpu_ctx_t *ctx, uint8_t *buf, int x0, int y0, int x1, int y1,
    float width, const color_t &color, bool blend);
static void raster_glyph(cpu_ctx_t *ctx, uint8_t *buf, int x, int y, const glyph_t &glyph,
    const color_t &color);

static inline uint8_t
f_to_u8(float v) {

	if (v < 0.0f)
		v = 0.0f;
	else if (v > 1.0f)
		v = 1.0f;

	return ((uint8_t)(v * 255.0f));
}

void
cpu_init(cpu_ctx_t *ctx) {

	memset(ctx->glyphs, 0x00, sizeof(ctx->glyphs));

	ctx->palBuf.assign((size_t)FLAME_WIDTH * FLAME_HEIGHT, 0x00);
	ctx->flameBuf.assign((size_t)FLAME_WIDTH * FLAME_HEIGHT * 3, 0x00);

	ctx->faceBytes = (size_t)BITMAP_WIDTH * BITMAP_HEIGHT * 4;
	ctx->faceBuf.assign(ctx->faceBytes, 0x00);

	ctx->palitInit = false;

	/* Filling flame palette, same as in the original program */
	for (size_t i = 0; i < 64; i ++) {
		ctx->palit[i + 0].r = (uint8_t)(i * 4);
		ctx->palit[i + 64].r = 0xff;
		ctx->palit[i + 64].g = (uint8_t)(i * 4);
		ctx->palit[i + 128].r = 0xff;
		ctx->palit[i + 128].g = 0xff;
		ctx->palit[i + 128].b = (uint8_t)(i * 4);
		ctx->palit[i + 192].r = 0xff;
		ctx->palit[i + 192].g = 0xff;
		ctx->palit[i + 192].b = 0xff;
	}
	ctx->palitInit = true;
}

/*
 * Small and fast pseudo random generator, arc4random() of the original program
 * is not portable enough.
 */
void
cpu_rng_seed(cpu_ctx_t *ctx, uint32_t seed) {

	ctx->rngState = (seed | 1u) ^ 0x5f3759dfu;

	/* Do not allow weak initial state */
	for (int i = 0; i < 8; i ++) {
		cpu_rand_byte(ctx);
	}
}

uint8_t
cpu_rand_byte(cpu_ctx_t *ctx) {

	ctx->rngState ^= ctx->rngState << 13;
	ctx->rngState ^= ctx->rngState >> 17;
	ctx->rngState ^= ctx->rngState << 5;

	return ((uint8_t)(ctx->rngState >> 16));
}

uint32_t
cpu_rand_val(cpu_ctx_t *ctx, uint32_t max_val) {

	return ((cpu_rand_byte(ctx) * 256u + cpu_rand_byte(ctx)) % (max_val + 1));
}

/* Flame updating, two pass flame gen method of the original program */
#ifdef REFERENCE_IMPL
void
cpu_flame_update(cpu_ctx_t *ctx) {
	size_t i, j;
	uint8_t tmp, color;
	uint8_t *pal_buf = ctx->palBuf.data();
	rgb_t *flame_buf = (rgb_t *)ctx->flameBuf.data();

	/* Flame seeds */
	for (i = 0; i < FLAME_WIDTH; i += 8) {
		color = cpu_rand_byte(ctx);
		for (j = 0; j < 8; j ++) {
			pal_buf[(i + j) * FLAME_HEIGHT + 0] = color; /* seed row of the field */
		}
	}

	for (i = 1; i < (FLAME_WIDTH - 1); i ++) {
		for (j = 1; j < (FLAME_HEIGHT - 1); j ++) {
			tmp = (uint8_t)((pal_buf[(i - 1) * FLAME_HEIGHT + j - 1] +
				pal_buf[i * FLAME_HEIGHT + j - 1] +
				pal_buf[(i + 1) * FLAME_HEIGHT + j - 1]) / 2.97f);
			if (tmp > 1) {
				tmp --;
			} else {
				tmp = 0;
			}
			pal_buf[i * FLAME_HEIGHT + j] = tmp;
		}
	}
	for (i = (FLAME_WIDTH - 2); i > 1; i --) {
		for (j = 1; j < (FLAME_HEIGHT - 1); j ++) {
			tmp = (uint8_t)((pal_buf[(i - 1) * FLAME_HEIGHT + j - 1] +
				pal_buf[i * FLAME_HEIGHT + j - 1] +
				pal_buf[(i + 1) * FLAME_HEIGHT + j - 1]) / 2.97f);
			if (tmp > 1) {
				tmp --;
			} else {
				tmp = 0;
			}
			pal_buf[i * FLAME_HEIGHT + j] = tmp;
			flame_buf[i * FLAME_HEIGHT + j] = ctx->palit[tmp];
		}
	}
}
#else /* !REFERENCE_IMPL */

/*
 * The same tick without any architecture specific code, so that this is also the code a CPU
 * without AVX2 runs.  The chains work on the field transposed: a chain pass is then one
 * contiguous run and its three taps are three shifted loads of the same run, and the transpose
 * is folded into the colorize, which is the pass that fills the buffer the texture is uploaded
 * from.  The buffers are kept apart because a lagged tap and the resolve both read the field as
 * the tick started, not as a chain left it.  The division is spelled in integers, which is what
 * the compiler computes for it anyway: the same byte as the float division of the version above
 * for every sum 0..765.  Windows as in the version above: the chains and the colorize do not
 * touch the seed column, the frame rows and the last column, the colorize does not touch row 1.
 */
#define FLAME_CELLS	((size_t)FLAME_WIDTH * FLAME_HEIGHT)
#define CHN(x, y)	((size_t)(x) * FLAME_HEIGHT + (y))	/* a cell of the scratch */
#define BUF(x, y)	((size_t)(y) * FLAME_WIDTH + (x))	/* a cell of the buffers of the context */

static uint8_t f_scratch_a[FLAME_CELLS];		/* the field, double buffered: the tick start and */
static uint8_t f_scratch_b[FLAME_CELLS];		/* the resolve output, the two swap every tick */
static uint8_t *f_start, *f_res;
static uint8_t f_chain_fwd[FLAME_CELLS];		/* the forward chain */
static uint8_t f_chain_bwd[FLAME_CELLS];		/* the backward chain */
static uint8_t f_seed[FLAME_WIDTH];			/* the seed bytes, eight cells of the column each */
static bool f_scratchInit = false;

static void
f_scratch_reset(void) {

	memset(f_scratch_a, 0x00, sizeof(f_scratch_a));
	memset(f_scratch_b, 0x00, sizeof(f_scratch_b));
	memset(f_chain_fwd, 0x00, sizeof(f_chain_fwd));
	memset(f_chain_bwd, 0x00, sizeof(f_chain_bwd));
	memset(f_seed, 0x00, sizeof(f_seed));
	f_start = f_scratch_a;
	f_res = f_scratch_b;
	f_scratchInit = true;
}

/* the division of the three taps as the compiler computes it: the floor of 100/297 of the sum */
static inline uint8_t
f_step(uint32_t sum) {
	uint8_t tmp;

	tmp = (uint8_t)(sum * 100u / 297u);
	if (tmp > 1) {
		tmp --;
	} else {
		tmp = 0;
	}

	return (tmp);
}

static void
f_seeds(cpu_ctx_t *ctx) {
	uint8_t *pal_buf;
	uint8_t color;
	size_t i, j;

	pal_buf = ctx->palBuf.data();

	for (i = 0; i < FLAME_WIDTH; i += 8) {
		color = cpu_rand_byte(ctx);
		for (j = 0; j < 8; j ++) {
			f_seed[i + j] = color;
			pal_buf[(i + j) * FLAME_HEIGHT + 0] = color; /* seed row of the field */
		}
	}
}

static void
f_seed_column(void) {
	size_t y;

	for (y = 0; y < FLAME_HEIGHT; y ++) {
		f_start[CHN(0, y)] = f_seed[y];
		f_chain_fwd[CHN(0, y)] = f_seed[y];
		f_chain_bwd[CHN(0, y)] = f_seed[y];
	}
}

static void
f_chain_fwd_pass(void) {
	const uint8_t *own, *lag;
	uint8_t *dst;
	size_t x, y;

	for (x = 1; x < (FLAME_WIDTH - 1); x ++) {
		own = &f_chain_fwd[CHN(x - 1, 0)];		/* the column the pass wrote last */
		lag = &f_start[CHN(x - 1, 0)];		/* the field as the tick started */
		dst = &f_chain_fwd[CHN(x, 0)];
		for (y = 1; y < (FLAME_HEIGHT - 1); y ++) {
			dst[y] = f_step(own[y - 1] + own[y] + lag[y + 1]);
		}
	}
}

static void
f_chain_bwd_pass(void) {
	const uint8_t *own, *lag;
	uint8_t *dst;
	size_t x, y;

	for (x = 1; x < (FLAME_WIDTH - 1); x ++) {
		own = &f_chain_bwd[CHN(x - 1, 0)];		/* the column the pass wrote last */
		lag = &f_chain_fwd[CHN(x - 1, 0)];		/* the backward chain lags on the forward one */
		dst = &f_chain_bwd[CHN(x, 0)];
		for (y = 2; y < (FLAME_HEIGHT - 1); y ++) {
			dst[y] = f_step(own[y + 1] + own[y] + lag[y - 1]);
		}
	}
}

static void
f_resolve(void) {
	uint8_t *dst;
	size_t x, y;

	for (x = 1; x < (FLAME_WIDTH - 1); x ++) {
		dst = &f_res[CHN(x, 0)];
		dst[1] = f_chain_fwd[CHN(x, 1)];		/* row 1 is the forward chain's */
		for (y = 2; y < (FLAME_HEIGHT - 1); y ++) {
			dst[y] = f_chain_bwd[CHN(x, y)];
		}
	}
	for (x = 1; x < FLAME_WIDTH; x ++) {		/* the frame rows are not chain cells */
		f_res[CHN(x, 0)] = f_start[CHN(x, 0)];
		f_res[CHN(x, FLAME_HEIGHT - 1)] = f_start[CHN(x, FLAME_HEIGHT - 1)];
	}
	for (y = 0; y < FLAME_HEIGHT; y++) {
		f_res[CHN(0, y)] = f_seed[y];		/* the seed column */
	}
}

static void
f_out(cpu_ctx_t *ctx) {
	uint8_t *pal_buf, *p;
	rgb_t *flame_buf;
	size_t x, y;

	pal_buf = ctx->palBuf.data();
	flame_buf = (rgb_t *)ctx->flameBuf.data();

	for (y = 1; y < (FLAME_HEIGHT - 1); y ++) {	/* the field, in the order of the buffers */
		p = &pal_buf[BUF(0, y)];
		p[0] = f_seed[y];				/* the seed column */
		for (x = 1; x < (FLAME_WIDTH - 1); x ++) {
			p[x] = f_res[CHN(x, y)];
		}
	}
	for (y = 2; y < (FLAME_HEIGHT - 1); y ++) {	/* the colorize */
		p = &pal_buf[BUF(0, y)];
		for (x = 1; x < (FLAME_WIDTH - 1); x ++) {
			flame_buf[BUF(x, y)] = ctx->palit[p[x]];
		}
	}
}

void
cpu_flame_update(cpu_ctx_t *ctx) {

	if (!f_scratchInit) {
		f_scratch_reset();
	}

	f_seeds(ctx);
	f_seed_column();
	f_chain_fwd_pass();
	f_chain_bwd_pass();
	f_resolve();
	f_out(ctx);

	/* the resolve output is the field as the next tick starts it */
	if (f_start == f_scratch_a) {
		f_start = f_scratch_b;
		f_res = f_scratch_a;
	} else {
		f_start = f_scratch_a;
		f_res = f_scratch_b;
	}
}
#endif /* REFERENCE_IMPL */

/*
 * Glyphs of digits from the font, FreeType part of the original program
 */
bool
cpu_glyphs_collect(cpu_ctx_t *ctx, const char *font_path) {
	FT_Library lib = NULL;
	FT_Face font = NULL;
	FT_GlyphSlot gliph = NULL;

	if (0 != FT_Init_FreeType(&lib))
		return (false);

	if (0 != FT_New_Face(lib, font_path, 0, &font))
		goto err_out;

	if (0 != FT_Set_Char_Size(font, (FONT_HEIGHT << 6), (FONT_HEIGHT << 6), 96, 96))
		goto err_out;

	gliph = font->glyph;
	for (size_t i = 0; i < nitems(ctx->glyphs); i ++) {
		if (0 != FT_Load_Char(font, (FT_ULong)('0' + i), FT_LOAD_RENDER)) {
			continue;
		}
		if (gliph->bitmap.width == 0 || gliph->bitmap.rows == 0)
			continue;

		ctx->glyphs[i].width = gliph->bitmap.width;
		ctx->glyphs[i].height = gliph->bitmap.rows;
		ctx->glyphs[i].top = gliph->bitmap_top;
		ctx->glyphs[i].left = gliph->bitmap_left;
		ctx->glyphs[i].bitmap.assign(gliph->bitmap.buffer,
			gliph->bitmap.buffer + gliph->bitmap.width * gliph->bitmap.rows);
	}

	FT_Done_Face(font);
	FT_Done_FreeType(lib);

	return (true);

err_out:
	FT_Done_Face(font);
	FT_Done_FreeType(lib);

	return (false);
}

////////////////////////////////////////////////////////////////////////////
// Software rasterizer used to compose cube face textures.
// Coordinates are y-up, buffer row 0 is the bottom row of the texture,
// this way texture coordinates of the original program can be used as is.

static void
raster_point(cpu_ctx_t *ctx, uint8_t *buf, int x, int y, const color_t &color, bool blend) {
	uint8_t *d;
	float a, da, oa;

	(void)ctx;

	if (x < 0 || y < 0 || x >= BITMAP_WIDTH || y >= BITMAP_HEIGHT)
		return;

	d = &buf[((size_t)y * BITMAP_WIDTH + x) * 4];

	if (!blend) {
		d[0] = f_to_u8(color.r);
		d[1] = f_to_u8(color.g);
		d[2] = f_to_u8(color.b);
		d[3] = f_to_u8(color.a);
		return;
	}

	/* source-over */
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

static void
raster_rect(cpu_ctx_t *ctx, uint8_t *buf, int x0, int y0, int x1, int y1,
    const color_t &color, bool blend) {

	for (int y = y0; y <= y1; y ++) {
		for (int x = x0; x <= x1; x ++) {
			raster_point(ctx, buf, x, y, color, blend);
		}
	}
}

static void
raster_triangle(cpu_ctx_t *ctx, uint8_t *buf, const float *p0, const float *p1,
    const float *p2, const color_t &color, bool blend) {
	float e0, e1, e2;
	int x0, y0, x1, y1;

	/* bounding box */
	x0 = (int)floorf(fminf(p0[0], fminf(p1[0], p2[0])));
	y0 = (int)floorf(fminf(p0[1], fminf(p1[1], p2[1])));
	x1 = (int)ceilf(fmaxf(p0[0], fmaxf(p1[0], p2[0])));
	y1 = (int)ceilf(fmaxf(p0[1], fmaxf(p1[1], p2[1])));

	for (int y = y0; y <= y1; y ++) {
		for (int x = x0; x <= x1; x ++) {
			const float px = x + 0.5f;
			const float py = y + 0.5f;

			e0 = (p1[0] - p0[0]) * (py - p0[1]) - (p1[1] - p0[1]) * (px - p0[0]);
			e1 = (p2[0] - p1[0]) * (py - p1[1]) - (p2[1] - p1[1]) * (px - p1[0]);
			e2 = (p0[0] - p2[0]) * (py - p2[1]) - (p0[1] - p2[1]) * (px - p2[0]);

			/* accept both winding directions, there is no culling in the original */
			if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))
				raster_point(ctx, buf, x, y, color, blend);
		}
	}
}

/* Thick line, used to draw the yellow octagon of the cube face */
static void
raster_line(cpu_ctx_t *ctx, uint8_t *buf, int x0, int y0, int x1, int y1, float width,
    const color_t &color, bool blend) {
	const int w = (int)(width + 0.5f);
	const int hw = w / 2;
	int dx, dy, sx, sy, err, e2, x, y;

	dx = abs(x1 - x0);
	dy = -abs(y1 - y0);
	sx = (x0 < x1) ? 1 : -1;
	sy = (y0 < y1) ? 1 : -1;
	err = dx + dy;
	x = x0;
	y = y0;

	for (;;) {
		for (int oy = -hw; oy <= w - hw; oy ++) {
			for (int ox = -hw; ox <= w - hw; ox ++) {
				raster_point(ctx, buf, x + ox, y + oy, color, blend);
			}
		}
		if (x == x1 && y == y1)
			break;
		e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y += sy;
		}
	}
}

/* Paste glyph to the face texture, glyph rows are stored top-down */
static void
raster_glyph(cpu_ctx_t *ctx, uint8_t *buf, int x, int y, const glyph_t &glyph,
    const color_t &color) {
	const uint8_t *bm = glyph.bitmap.data();
	color_t c = color;

	if (glyph.width == 0 || glyph.height == 0 || bm == nullptr)
		return;

	for (uint32_t row = 0; row < glyph.height; row ++) {
		for (uint32_t col = 0; col < glyph.width; col ++) {
			const uint8_t coverage = bm[row * glyph.width + col];
			if (coverage == 0)
				continue;
			c.a = color.a * 0.97f * (coverage / 255.0f);
			/* top row of the glyph goes to the top of the glyph area */
			raster_point(ctx, buf, x + (int)col, y + (int)(glyph.height - 1 - row), c, true);
		}
	}
}

/*
 * Compose cube face texture, see draw_time_edge_texture() of the original
 * program: background, borders, corner triangles, yellow line and two digits.
 */
uint8_t *
cpu_face_compose(cpu_ctx_t *ctx, uint32_t value) {
	size_t i;
	uint32_t x;
	uint8_t digits[2];
	uint8_t *buf;
	const uint32_t y = ((BITMAP_HEIGHT - FONT_HEIGHT) / 2);
	const glyph_t *glyph;

	if (99 < value)
		return (nullptr);

	buf = ctx->faceBuf.data();
	memset(buf, 0x00, ctx->faceBytes);

	digits[0] = (uint8_t)(value / 10);
	digits[1] = (uint8_t)(value % 10);

	/* Background quad, borders and corner triangles are drawn without blending */
	raster_rect(ctx, buf, (int)faceBackgroundRect[0], (int)faceBackgroundRect[1],
		(int)faceBackgroundRect[2], (int)faceBackgroundRect[3], colorBackground, false);

	raster_rect(ctx, buf, (int)faceBottomRect[0], (int)faceBottomRect[1],
		(int)faceBottomRect[2], (int)faceBottomRect[3], colorBorder, false);
	raster_rect(ctx, buf, (int)faceLeftRect[0], (int)faceLeftRect[1],
		(int)faceLeftRect[2], (int)faceLeftRect[3], colorBorder, false);
	raster_rect(ctx, buf, (int)faceRightRect[0], (int)faceRightRect[1],
		(int)faceRightRect[2], (int)faceRightRect[3], colorBorder, false);
	raster_rect(ctx, buf, (int)faceTopRect[0], (int)faceTopRect[1],
		(int)faceTopRect[2], (int)faceTopRect[3], colorBorder, false);

	/* corner triangles, in the original program they are drawn right after the
	 * borders without changing the color, so they get the border color */
	for (i = 0; i < nitems(faceTriangles); i ++) {
		raster_triangle(ctx, buf, &faceTriangles[i][0], &faceTriangles[i][2],
			&faceTriangles[i][4], colorTriangles, false);
	}

	/* Lines */
	for (i = 0; i < nitems(faceLineLoop); i ++) {
		const size_t n = (i + 1) % nitems(faceLineLoop);
		raster_line(ctx, buf, (int)faceLineLoop[i][0], (int)faceLineLoop[i][1],
			(int)faceLineLoop[n][0], (int)faceLineLoop[n][1], LINE_WIDTH, colorLine, false);
	}

	/* Draw glyphs, they are blended over the decoration */
	x = ((BITMAP_WIDTH / 2) - (ctx->glyphs[digits[0]].width +
		(uint32_t)ctx->glyphs[digits[0]].left));
	for (i = 0; i < 2; i ++) {
		glyph = &ctx->glyphs[digits[i]];
		raster_glyph(ctx, buf, (int)x, (int)y, *glyph, colorGlyph);
		x += (glyph->width + (uint32_t)glyph->left);
	}

	return (buf);
}

////////////////////////////////////////////////////////////////////////////
// Geometry, texture coordinates are normalized and colors are baked in,
// see the drawing code of the original program

/*
 * Barycentric attribute of every vertex, see vertex_t::bary in src/cpu.h and the
 * 'u_edge_aa' branch of the shaders. The shader measures the distance to the border
 * of the quad a triangle belongs to as min(bary[0], bary[1]), so the two vertices of
 * the quad diagonal get the slots 0 and 1 and the apex of each triangle gets the slot
 * 2: the diagonal never becomes the minimum and stays invisible, only the real quad
 * borders get the smooth one pixel wide coverage ramp.
 *
 * The table matches the quad index orders used by the builders below, {0,1,2 / 0,2,3}
 * and {0,3,2 / 0,2,1}: in both of them the diagonal of the first triangle is held by
 * the positions 0 and 2, and the diagonal of the second one by the positions 0 and 1.
 */
static const int barySlot[6] = { 0, 2, 1, 0, 1, 2 };

static void
vertex_set_bary(vertex_t *v, int slot) {

	memset(v->bary, 0x00, sizeof(v->bary));
	v->bary[slot] = 1.0f;
}
void
cpu_build_cube_mesh(std::vector<vertex_t> &mesh) {
	static const int idx[6] = { 0, 1, 2, 0, 2, 3 };

	mesh.clear();

	for (size_t f = 0; f < nitems(cube_faces); f ++) {
		for (int k = 0; k < 6; k ++) {
			const int i = idx[k];
			vertex_t v;

			memcpy(v.pos, cube_faces[f].pos[i], sizeof(v.pos));
			memcpy(v.normal, cube_faces[f].normal, sizeof(v.normal));
			memcpy(v.color, &colorCube, sizeof(v.color));
			v.tex[0] = cube_faces[f].tex[i][0] * TEX_SCALE;
			v.tex[1] = cube_faces[f].tex[i][1] * TEX_SCALE;
			vertex_set_bary(&v, barySlot[k]);

			mesh.push_back(v);
		}
	}
}

/* Flame background quad, see the original drawing code */
void
cpu_build_flame_quad(std::vector<vertex_t> &mesh, float aspect) {
	static const int idx[6] = { 0, 1, 2, 0, 2, 3 };

	mesh.clear();

	for (int k = 0; k < 6; k ++) {
		const int i = idx[k];
		vertex_t v;

		v.pos[0] = flameQuadPos[i][0] * aspect;
		v.pos[1] = flameQuadPos[i][1];
		v.pos[2] = flameQuadPos[i][2];
		v.normal[0] = 0.0f;
		v.normal[1] = 0.0f;
		v.normal[2] = 1.0f;
		memcpy(v.color, &colorFlame, sizeof(v.color));
		v.tex[0] = flameQuadTex[i][0] * (1.0f / FLAME_WIDTH);
		v.tex[1] = flameQuadTex[i][1] * (1.0f / FLAME_HEIGHT);
		vertex_set_bary(&v, barySlot[k]);

		mesh.push_back(v);
	}
}

/* Spheres between cubes, replaces gluSphere() of the original program */
void
cpu_build_sphere_mesh(std::vector<vertex_t> &mesh) {
	/* winding must match the outward (radial) normals, as gluSphere() does: with
	 * the {lat0,lon0} {lat0,lon1} {lat1,lon1} {lat1,lon0} quad order the two
	 * triangles of the quad are (0,3,2) and (0,2,1). A reversed winding would
	 * make the visible hemisphere back facing and the shader would flip its
	 * normals (two sided lighting), so every pixel would get ndl = 0 and the
	 * sphere would look like a flat circle painted with ambient only. */
	static const int idx[6] = { 0, 3, 2, 0, 2, 1 };
	const float step_lat = (float)(M_PI / SPHERE_STACKS);
	const float step_lon = (float)(2.0 * M_PI / SPHERE_SLICES);

	mesh.clear();

	for (int i = 0; i < SPHERE_STACKS; i ++) {
		const float lat0 = (float)(-M_PI / 2.0) + i * step_lat;
		const float lat1 = lat0 + step_lat;

		for (int j = 0; j < SPHERE_SLICES; j ++) {
			const float lon0 = j * step_lon;
			const float lon1 = lon0 + step_lon;
			const float p[4][2] = {
				{ lat0, lon0 }, { lat0, lon1 }, { lat1, lon1 }, { lat1, lon0 }
			};

			for (int k = 0; k < 6; k ++) {
				const int n = idx[k];
				const float la = p[n][0];
				const float lo = p[n][1];
				vertex_t v;

				v.pos[0] = SPHERE_RADIUS * cosf(la) * cosf(lo);
				v.pos[1] = SPHERE_RADIUS * sinf(la);
				v.pos[2] = SPHERE_RADIUS * cosf(la) * sinf(lo);
				/* normals of the sphere centered at origin are its positions */
				v.normal[0] = v.pos[0] / SPHERE_RADIUS;
				v.normal[1] = v.pos[1] / SPHERE_RADIUS;
				v.normal[2] = v.pos[2] / SPHERE_RADIUS;
				memcpy(v.color, &colorSphere, sizeof(v.color));
				v.tex[0] = 0.0f;
				v.tex[1] = 0.0f;
				vertex_set_bary(&v, barySlot[k]);

				mesh.push_back(v);
			}
		}
	}
}

/*
 * Geometry of the 'Drawing flame reflections on cube edges.' block of the
 * original program (it is disabled there by '#if 0'): the same cube geometry as
 * cpu_build_cube_mesh(), but textured with the small area of the flame texture
 * from cube_reflection_tex[] and drawn with the reflection color.
 */
void
cpu_build_cube_reflection_mesh(std::vector<vertex_t> &mesh) {
	static const int idx[6] = { 0, 1, 2, 0, 2, 3 };

	mesh.clear();

	for (size_t f = 0; f < nitems(cube_faces); f ++) {
		for (int k = 0; k < 6; k ++) {
			const int i = idx[k];
			vertex_t v;

			memcpy(v.pos, cube_faces[f].pos[i], sizeof(v.pos));
			memcpy(v.normal, cube_faces[f].normal, sizeof(v.normal));
			memcpy(v.color, &colorReflection, sizeof(v.color));
			v.tex[0] = cube_reflection_tex[f][i][0] * (1.0f / FLAME_WIDTH);
			v.tex[1] = cube_reflection_tex[f][i][1] * (1.0f / FLAME_HEIGHT);
			vertex_set_bary(&v, barySlot[k]);

			mesh.push_back(v);
		}
	}
}

/*
 * Fullscreen quad of the post process pass. The render target and the framebuffer
 * of Kodi have their origin at the lower left corner, so the pass is a plain copy
 * without any flipping and the quad is given in normalized device coordinates.
 */
void
cpu_build_post_quad(std::vector<vertex_t> &mesh) {
	static const int idx[6] = { 0, 3, 2, 0, 2, 1 }; /* counter clockwise, as cpu_build_sphere_mesh() */
	static const float pos[4][2] = {
		{ -1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, -1.0f }
	};
	static const float tex[4][2] = {
		{ 0.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }
	};

	mesh.clear();

	for (int k = 0; k < 6; k ++) {
		const int i = idx[k];
		vertex_t v;

		v.pos[0] = pos[i][0];
		v.pos[1] = pos[i][1];
		v.pos[2] = 0.0f;
		v.normal[0] = 0.0f;
		v.normal[1] = 0.0f;
		v.normal[2] = 1.0f;
		memcpy(v.color, &colorCube, sizeof(v.color));
		v.tex[0] = tex[i][0];
		v.tex[1] = tex[i][1];
		vertex_set_bary(&v, barySlot[k]);

		mesh.push_back(v);
	}
}
