/*
 *  Copyright (C) 2002-2020 Naezzhy Petr(Наезжий Пётр) <petn@mail.ru>
 *  Copyright (C) 2020-2026 Rozhuk Ivan <rozhuk.im@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause
 *  See LICENSE.md for more information.
 */

/*
 *  CPU part of the 3D Clock screensaver: scene geometry, flame field, glyphs
 *  rendered by FreeType and the software rasterizer used to compose cube face
 *  textures.
 *
 *  No OpenGL and no Kodi dependencies here, this allows to use it from
 *  the add-on and from the tools/make_preview software renderer.
 */

#pragma once

#include <cstdint>
#include <vector>

#ifndef nitems
#define nitems(_a)		(sizeof((_a)) / sizeof((_a)[0]))
#endif

#define DIGITS_COUNT		10
#define FONT_HEIGHT		256
#define BITMAP_WIDTH		512
#define BITMAP_HEIGHT		512

#define FLAME_WIDTH		1024
#define FLAME_HEIGHT		1024

#define CUBES_COUNT		3
#define SPHERE_RADIUS		0.1f
#define SPHERE_SLICES		16
#define SPHERE_STACKS		16

/* Geometry of the cube face decoration, see cpu_face_compose() */
#define BORDER_WIDTH		20.0f
#define LINE_WIDTH		3.0f
#define CATHET			90.0f
#define LINE_CONST		0.8f

/* Camera of the original program:
 *
 *	gluPerspective(50, aspect, 0.5, 500)
 *	gluLookAt(0, 0, 6, 0, 0, 0, 0, 1, 0);
 *	glLoadIdentity();	<-- cancels the gluLookAt() above!
 *
 * So the modelview of the original program is identity when the scene is drawn:
 * the eye stays at the origin, the flame quad is 10 units in front of the eye
 * (glTranslatef(0, 0, -10)) and fills the whole screen, the cubes are 5.5 units
 * in front of the eye. Keep the view matrix as identity, applying the gluLookAt()
 * here moves everything 6 units away: cubes become half the size and the flame
 * no more covers the screen.
 */
#define CAMERA_FOV_DEG		50.0f
#define CAMERA_NEAR		0.5f
#define CAMERA_FAR		500.0f

/* Light parameters of the original fixed function pipeline */
static const float light0Diffuse[3] = { 1.0f, 1.0f, 1.0f };
static const float light0Ambient[3] = { 0.3f, 0.3f, 0.3f };
static const float light0Direction[3] = { 0.0f, 0.0f, 1.0f };
static const float lightGlobalAmbient[3] = { 0.2f, 0.2f, 0.2f };

/* Objects positions, see the original program */
static const float cube_x[CUBES_COUNT] = { -2.0f, 0.0f, 2.0f };
static const float sphere_x[] = { 1.0f, 1.0f, -1.0f, -1.0f };
static const float sphere_y[] = { 0.2f, -0.2f, 0.2f, -0.2f };
static const float range_z = -5.5f;

/* Colors used to compose cube face textures and to draw geometry */
typedef struct color_s {
	float r;
	float g;
	float b;
	float a;
} color_t;

typedef struct rgb_s {
	uint8_t r;
	uint8_t g;
	uint8_t b;
} rgb_t;

/* Glyph of the digit, rendered by FreeType */
typedef struct glyph_s {
	uint32_t width;
	uint32_t height;
	int32_t top;
	int32_t left;
	std::vector<uint8_t> bitmap; /* coverage map, rows stored top-down */
} glyph_t;

/* Interleaved vertex used by all geometry */
typedef struct vertex_s {
	float pos[3];
	float normal[3];
	float color[4];
	float tex[2];
	float bary[3]; /* barycentric attribute of the triangle, see cpu.cpp */
} vertex_t;

static const color_t colorBackground = { 0.0f, 0.1f, 0.1f, 0.9f };
static const color_t colorBorder = { 0.1f, 0.1f, 1.0f, 0.9f };
/* corner triangles: the original program does not change the color between the
 * borders and the corner triangles, they are drawn with the border color; only
 * the octagon line is yellow */
static const color_t colorTriangles = { 0.1f, 0.1f, 1.0f, 0.9f };
static const color_t colorLine = { 1.0f, 0.9f, 0.1f, 0.7f };
static const color_t colorGlyph = { 1.0f, 1.0f, 1.0f, 0.9f };
static const color_t colorCube = { 1.0f, 1.0f, 1.0f, 1.0f };
static const color_t colorSphere = { 0.4f, 0.2f, 0.2f, 1.0f };
static const color_t colorFlame = { 1.0f, 1.0f, 1.0f, 0.9f };
/* color of the flame reflections on cube edges, see the disabled
 * 'Drawing flame reflections on cube edges.' block of the original program */
static const color_t colorReflection = { 0.3f, 0.0f, 0.0f, 0.5f };

/*
 * Cube faces copied from the original program: position, normal and texture
 * coordinates of the four vertices of each face, texture coordinates are
 * in pixels of the face texture.
 */
typedef struct cube_face_s {
	float pos[4][3];
	float normal[3];
	float tex[4][2];
} cube_face_t;

#define TEX_SCALE		(1.0f / BITMAP_WIDTH)

static const cube_face_t cube_faces[6] = {
	{	/* front */
		{ { 0.5f, 0.5f, 0.5f }, { -0.5f, 0.5f, 0.5f },
		  { -0.5f, -0.5f, 0.5f }, { 0.5f, -0.5f, 0.5f } },
		{ 0.0f, 0.0f, 0.2f },
		{ { 512.0f, 512.0f }, { 0.0f, 512.0f },
		  { 0.0f, 0.0f }, { 512.0f, 0.0f } }
	},
	{	/* back */
		{ { -0.5f, -0.5f, -0.5f }, { -0.5f, 0.5f, -0.5f },
		  { 0.5f, 0.5f, -0.5f }, { 0.5f, -0.5f, -0.5f } },
		{ 0.0f, 0.0f, -0.2f },
		{ { 512.0f, 0.0f }, { 512.0f, 512.0f },
		  { 0.0f, 512.0f }, { 0.0f, 0.0f } }
	},
	{	/* top */
		{ { 0.5f, 0.5f, 0.5f }, { 0.5f, 0.5f, -0.5f },
		  { -0.5f, 0.5f, -0.5f }, { -0.5f, 0.5f, 0.5f } },
		{ 0.0f, 0.2f, 0.0f },
		{ { 0.0f, 0.0f }, { 512.0f, 0.0f },
		  { 512.0f, 512.0f }, { 0.0f, 512.0f } }
	},
	{	/* bottom */
		{ { -0.5f, -0.5f, -0.5f }, { 0.5f, -0.5f, -0.5f },
		  { 0.5f, -0.5f, 0.5f }, { -0.5f, -0.5f, 0.5f } },
		{ 0.0f, -0.2f, 0.0f },
		{ { 512.0f, 512.0f }, { 0.0f, 512.0f },
		  { 0.0f, 0.0f }, { 512.0f, 0.0f } }
	},
	{	/* right */
		{ { 0.5f, 0.5f, 0.5f }, { 0.5f, -0.5f, 0.5f },
		  { 0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, -0.5f } },
		{ 0.2f, 0.0f, 0.0f },
		{ { 0.0f, 512.0f }, { 0.0f, 0.0f },
		  { 512.0f, 0.0f }, { 512.0f, 512.0f } }
	},
	{	/* left */
		{ { -0.5f, -0.5f, -0.5f }, { -0.5f, -0.5f, 0.5f },
		  { -0.5f, 0.5f, 0.5f }, { -0.5f, 0.5f, -0.5f } },
		{ -0.2f, 0.0f, 0.0f },
		{ { 0.0f, 0.0f }, { 512.0f, 0.0f },
		  { 512.0f, 512.0f }, { 0.0f, 512.0f } }
	}
};

/*
 * Texture coordinates of the 'Drawing flame reflections on cube edges.' block of
 * the original program (the block is disabled there by '#if 0'). The original
 * program addresses the flame texture in pixels and samples the area between
 * (BITMAP_WIDTH / 16, BITMAP_HEIGHT / 16) and (BITMAP_WIDTH / 8, BITMAP_HEIGHT / 8),
 * that is 32..64 pixels of the 512x512 face texture grid. Faces and vertices are
 * listed in the same order as cube_faces[] above, so the cube geometry can be
 * reused for this pass.
 */
#define REF_TEX_LO		32.0f	/* BITMAP_WIDTH / 16, BITMAP_HEIGHT / 16 */
#define REF_TEX_HI		64.0f	/* BITMAP_WIDTH / 8, BITMAP_HEIGHT / 8 */

static const float cube_reflection_tex[6][4][2] = {
	{ { REF_TEX_HI, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_HI },
	  { REF_TEX_LO, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_LO } },	/* front */
	{ { REF_TEX_LO, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_LO },
	  { REF_TEX_HI, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_HI } },	/* back */
	{ { REF_TEX_LO, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_LO },
	  { REF_TEX_HI, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_HI } },	/* top */
	{ { REF_TEX_HI, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_HI },
	  { REF_TEX_LO, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_LO } },	/* bottom */
	{ { REF_TEX_HI, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_HI },
	  { REF_TEX_LO, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_LO } },	/* right */
	{ { REF_TEX_LO, REF_TEX_HI }, { REF_TEX_LO, REF_TEX_LO },
	  { REF_TEX_HI, REF_TEX_LO }, { REF_TEX_HI, REF_TEX_HI } }	/* left */
};

/*
 * Coordinates of the cube face decoration, see draw_time_edge_texture() of
 * the original program. Coordinates are y-up, so buffers generated by
 * cpu_face_compose() can be uploaded to OpenGL without flipping.
 */
static const float faceBackgroundRect[4] = { 0.0f, 0.0f,
	(BITMAP_WIDTH - 1), (BITMAP_HEIGHT - 1) };
static const float faceBottomRect[4] = { 0.0f, 0.0f,
	(BITMAP_WIDTH - 1), BORDER_WIDTH };
static const float faceLeftRect[4] = { 0.0f, 0.0f,
	BORDER_WIDTH, (BITMAP_HEIGHT - 1) };
static const float faceRightRect[4] = { (BITMAP_WIDTH - 1 - BORDER_WIDTH), 0.0f,
	(BITMAP_WIDTH - 1), (BITMAP_HEIGHT - 1) };
static const float faceTopRect[4] = { 0.0f, (BITMAP_HEIGHT - 1 - BORDER_WIDTH),
	(BITMAP_WIDTH - 1), (BITMAP_HEIGHT - 1) };

static const float faceTriangles[4][6] = {
	{ 0.0f, 0.0f,	CATHET, 0.0f,	0.0f, CATHET },			/* bottom-left */
	{ (BITMAP_WIDTH - 1), 0.0f,	(BITMAP_WIDTH - 1 - CATHET), 0.0f,
	  (BITMAP_WIDTH - 1), CATHET },					/* bottom-right */
	{ 0.0f, (BITMAP_HEIGHT - 1),	CATHET, (BITMAP_HEIGHT - 1),
	  0.0f, (BITMAP_HEIGHT - 1 - CATHET) },				/* top-left */
	{ (BITMAP_WIDTH - 1), (BITMAP_HEIGHT - 1),
	  (BITMAP_WIDTH - 1 - CATHET), (BITMAP_HEIGHT - 1),
	  (BITMAP_WIDTH - 1), (BITMAP_HEIGHT - 1 - CATHET) }		/* top-right */
};

static const float faceLineLoop[8][2] = {
	{ CATHET * LINE_CONST, BORDER_WIDTH },
	{ (BITMAP_WIDTH - 1 - CATHET * LINE_CONST), BORDER_WIDTH },
	{ (BITMAP_WIDTH - 1 - BORDER_WIDTH), CATHET * LINE_CONST },
	{ (BITMAP_WIDTH - 1 - BORDER_WIDTH), (BITMAP_HEIGHT - 1 - CATHET * LINE_CONST) },
	{ (BITMAP_WIDTH - 1 - CATHET * LINE_CONST), (BITMAP_HEIGHT - 1 - BORDER_WIDTH) },
	{ CATHET * LINE_CONST, (BITMAP_HEIGHT - 1 - BORDER_WIDTH) },
	{ BORDER_WIDTH, (BITMAP_HEIGHT - 1 - CATHET * LINE_CONST) },
	{ BORDER_WIDTH, CATHET * LINE_CONST }
};

/* Flame quad of the original program, positions and texture coordinates */
static const float flameQuadPos[4][3] = {
	{ -5.0f, -5.2f, 0.0f },
	{ -5.0f, 4.0f, 0.0f },
	{ 5.0f, 4.0f, 0.0f },
	{ 5.0f, -5.2f, 0.0f }
};
static const float flameQuadTex[4][2] = {
	{ 0.0f, 0.0f },
	{ (((float)FLAME_WIDTH / 2) - 1), 0.0f },
	{ (((float)FLAME_WIDTH / 2) - 1), ((float)FLAME_HEIGHT - 1) },
	{ 0.0f, ((float)FLAME_HEIGHT - 1) }
};

/* Context of the CPU part, all buffers are owned by it */
typedef struct cpu_ctx_s {
	glyph_t glyphs[DIGITS_COUNT];	/* digits 0..9 */
	rgb_t palit[256];		/* flame palette */
	std::vector<uint8_t> palBuf;	/* flame field, FLAME_WIDTH x FLAME_HEIGHT */
	std::vector<uint8_t> flameBuf;	/* flame field as RGB, FLAME_WIDTH x FLAME_HEIGHT */
	std::vector<uint8_t> faceBuf;	/* composed cube face texture, RGBA */
	uint32_t rngState;
	size_t faceBytes;
	bool palitInit;
} cpu_ctx_t;

/* Buffers allocation and flame palette */
void cpu_init(cpu_ctx_t *ctx);

/*
 * Fill glyphs of digits 0..9 from the font file, FreeType part of the original
 * program. Must be called before cpu_face_compose().
 */
bool cpu_glyphs_collect(cpu_ctx_t *ctx, const char *font_path);

/* Random used by the flame and by the initial cubes rotation */
void cpu_rng_seed(cpu_ctx_t *ctx, uint32_t seed);
uint8_t cpu_rand_byte(cpu_ctx_t *ctx);
uint32_t cpu_rand_val(cpu_ctx_t *ctx, uint32_t max_val);

/* Flame updating, same two pass flame gen method as in the original program */
void cpu_flame_update(cpu_ctx_t *ctx);

/*
 * Compose cube face texture: background, borders, corner triangles, yellow
 * line and two digits, see draw_time_edge_texture().
 * Returned buffer row 0 is the bottom row of the texture.
 */
uint8_t *cpu_face_compose(cpu_ctx_t *ctx, uint32_t value);

/* Geometry, texture coordinates are normalized and colors are baked in */
void cpu_build_cube_mesh(std::vector<vertex_t> &mesh);
void cpu_build_cube_reflection_mesh(std::vector<vertex_t> &mesh);
void cpu_build_flame_quad(std::vector<vertex_t> &mesh, float aspect);
void cpu_build_sphere_mesh(std::vector<vertex_t> &mesh);
/* fullscreen quad of the post process pass, positions are normalized device
 * coordinates and texture coordinates map 1:1 */
void cpu_build_post_quad(std::vector<vertex_t> &mesh);
