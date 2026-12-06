/*
 *  Copyright (C) 2002-2020 Naezzhy Petr(Наезжий Пётр) <petn@mail.ru>
 *  Copyright (C) 2020-2026 Rozhuk Ivan <rozhuk.im@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause
 *  See LICENSE.md for more information.
 */

/*
 *  3D Clock screensaver for Kodi, based on the standalone OpenGL screensaver:
 *  https://github.com/rozhuk-im/3dclock_screensaver
 */

#pragma once

#include "cpu.h"

#include <kodi/addon-instance/Screensaver.h>
#include <kodi/gui/gl/Shader.h>

#include <glm/glm.hpp>

#include <string>
#include <vector>

/*
 * Post process antialiasing modes, see the 'antialiasing' setting. They are mutually
 * exclusive because all of them decide what the render target of the scene is.
 */
enum {
	AA_OFF = 0,	/* draw directly into the framebuffer of Kodi, as before */
	AA_FXAA = 1,	/* draw into an offscreen target, filter it with FXAA */
	AA_SSAA2X = 2	/* draw into an offscreen target of double size, box filter it */
};

/* Modes of the post process shader, must match the defines of the shaders */
#define POST_MODE_COPY		0
#define POST_MODE_FXAA		1
#define POST_MODE_BOX2X		2

/*
 * Flame implementations, see the 'flame_backend' setting. Both produce the same
 * FLAME_WIDTH x FLAME_HEIGHT pixels texture for the scene, the only difference is
 * which part does the per pixel work.
 */
enum {
	FLAME_CPU = 0,	/* cpu_flame_update() fills the buffer, the add-on uploads it */
	FLAME_GPU = 1	/* the flame shader does the per pixel work, see CFlameShader below */
};

/* Modes of the flame shader, must match the defines of the shaders */
#define FLAME_MODE_CHAIN	0	/* one column of a chain, the gate is the column uniform */
#define FLAME_MODE_RESOLVE	1	/* assemble the field a chain scattered over its slots */
#define FLAME_MODE_COLORIZE	2	/* palette step, the CPU version does it in its second loop */

/*
 * Cube face textures, one texture per time value of 00..59, direct indexed by value and
 * lazy on purpose: the texture of a value is made on its first use and the cache holds its
 * id afterwards, so a value which shows up again is served by the id alone - no glyph work,
 * no software rasterizer and no upload on those frames. Only the values the clock reaches get
 * a texture, but a running clock reaches all of them - the seconds cube runs over 00..59 every
 * minute - so the cache is filled to its full size within the first minute of a run.
 *
 * A texture is BITMAP_WIDTH x BITMAP_HEIGHT RGBA, so the full cache is 60 MB, and that is what
 * the laziness trades for making a value once per run instead of once per change of it.
 */
#define FACE_CACHE_COUNT	60

/* Cube with the face texture, one cube per time value */
typedef struct cube_state_s {
	uint32_t digit;		/* the time value the cube shows */
	GLuint texture;		/* the cache entry of that value, see faceTextureFor() */
	float x;
	float y;
	float d_y;
	float angle_x;
	float angle_y;
} cube_state_t;

/* GL state of Kodi saved before rendering and restored after */
typedef struct gl_state_s {
	GLint viewport[4];
	GLint activeTexture;
	GLint textureBinding2D;
	GLint blendSrcRGB;
	GLint blendDstRGB;
	GLint depthFunc;
	GLint framebufferBinding;
	bool blend;
	bool depthTest;
	bool cullFace;
	bool texture2DEnabled;
} gl_state_t;

/*
 * Offscreen render target of the post process pass: the scene is drawn into it and
 * the post process shader copies the result back into the framebuffer of Kodi. The
 * spheres need a depth buffer here, the render system of Kodi creates its framebuffer
 * without multisample buffers, so MSAA is not an option on it.
 */
typedef struct rt_ctx_s {
	GLuint fbo = 0;
	GLuint colorTex = 0;
	GLuint depthRb = 0;
	uint32_t width = 0;
	uint32_t height = 0;
} rt_ctx_t;

/*
 * GPU flame state, the buffers of the chained pipeline: a tick runs 1022 column passes
 * per chain (see resources/shaders/GL/flame_frag.glsl for the rules and for the mapping
 * of the CPU buffer to pixels), the field textures hold the flame field values (the same
 * values as the palBuf of the CPU version, one byte per pixel in the red channel).
 *
 *   state   the field as the tick starts it, that is what the previous tick resolved,
 *           the texture the forward chain reads for the taps the CPU reads from the
 *           buffer of the previous tick; it is also what the colorize pass samples
 *   fwd[2]  the ping-pong slots of the forward chain, the seed column x = 0 lives in
 *           slot 0 (the CPU wrote it before it ran its loops, the shader reads it from
 *           the seed texture)
 *   bwd_in  the result of the forward chain, assembled by the resolve pass: the texture
 *           the backward chain reads for the taps the CPU reads from before its loop
 *   bwd[2]  the ping-pong slots of the backward chain
 *   color   what the scene samples, the palette of the resolved field, the same layout
 *           as the texture that the CPU path uploads
 *   seed    128 x 1, fed by the CPU on every tick with the same cpu_rand_byte() that the
 *           CPU flame uses, one byte per 8 pixels block of the seed column
 *
 * A chain pass reads the column the previous pass wrote, so two slots per chain are
 * enough and no pass ever reads the texture it writes; the slots hold only the columns
 * the passes wrote into them, the resolves assemble the whole field from them by the
 * parity of the column.
 *
 * DOUBLE BUFFERING. The three buffers a tick shares with somebody outside the tick have a
 * front and a back pair and the tick swaps them - at its top for the seed and for the color
 * and at the end of the chains for the state - so that a tick neither writes what somebody
 * else may still be using nor reads what a pass of this very tick has just written:
 *
 *   state  the resolve writes the back pair and the swap gives it to the next tick; the
 *          forward chain of a tick reads the pair the previous tick resolved and the
 *          colorize reads the pair the resolve of this tick wrote. It is the same data the
 *          single buffered pipeline was verified on, the boundary cells the chains never
 *          wrote are carried from tick to tick either way, so nothing of that verification
 *          moves here
 *   seed   the CPU uploads the bytes of a tick into the pair the previous tick did not touch
 *          at all and the swap makes it the pair the passes of this tick sample
 *   color  the colorize writes the back pair and the scene samples the front one: the
 *          field on the screen is the one the previous tick colorized. One tick of latency
 *          is what double buffering costs and it is the whole point - the texture the
 *          scene samples is never a texture the pipeline is writing.
 *
 * The units are the other half of the separation. The scene and the post process pass
 * sample the unit 0 and so do the shaders of Kodi, which keeps its own textures there; the
 * pipeline keeps to its own units, see FLAME_UNIT_* of the .cpp, and the save/restore
 * around a tick covers all of them so that the host is left as it was found.
 */
typedef struct flame_gpu_ctx_s {
	GLuint stateTex[2] = { 0, 0 };	/* the field as the tick starts it, the front pair */
	GLuint stateFbo[2] = { 0, 0 };
	GLuint fwdTex[2] = { 0, 0 };
	GLuint fwdFbo[2] = { 0, 0 };
	GLuint bwdInTex = 0;
	GLuint bwdInFbo = 0;
	GLuint bwdTex[2] = { 0, 0 };
	GLuint bwdFbo[2] = { 0, 0 };
	GLuint colorTex[2] = { 0, 0 };	/* what the scene samples, the front pair */
	GLuint colorFbo[2] = { 0, 0 };
	GLuint seedTex[2] = { 0, 0 };	/* the pair the CPU uploaded into last, see above */
	std::vector<uint8_t> seedBuf;	/* one RGBA texel per 8 pixels block of the seed column */
	uint32_t stateCur = 0;		/* the pair a tick runs on, the resolve writes the other */
	uint32_t seedCur = 0;		/* the pair the passes sample, the upload fills the other */
	uint32_t colorCur = 0;		/* the pair the scene samples, the colorize writes the other */
	/* the state of Kodi saved by gpu_flame_setup() before the first pass of a tick and
	 * restored by gpu_flame_teardown() after the last one: the tick changes the viewport,
	 * the scissor test, the render target, the vertex buffer, the attributes, the program
	 * and the texture units it samples */
	GLint savedViewport[4] = { 0, 0, 0, 0 };
	GLint savedScissor[4] = { 0, 0, 0, 0 };
	GLint savedActiveTexture = 0;
	GLint savedBuffer = 0;
	GLint savedTexBinding[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	bool savedScissorTest = false;
	bool savedCullFace = false;
	/* the last values gpu_flame_draw() sent to GL, a chain sets its mode, its window, its
	 * lags, its samplers and its render target once for all of its passes, so the cache
	 * keeps it from sending them again 1022 times; reset by gpu_flame_setup() */
	GLuint lastFbo = 0xffffffffu;
	GLuint lastTex[8] = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
		0xffffffffu, 0xffffffffu, 0xffffffffu };
	int lastMode = -2;
	int lastColumn = -2;
	int lastWindow[2] = { -2, -2 };
	int lastLag[3] = { -2, -2, -2 };
} flame_gpu_ctx_t;
/*
 * Shader of the post process pass, see resources/shaders/GL/post_vert.glsl and
 * resources/shaders/GL/post_frag.glsl, the GLES pair has the same file names. Its
 * uniform and attribute locations are used by the add-on class below when it draws
 * the fullscreen quad of the pass.
 */
class ATTR_DLL_LOCAL CPostShader : public kodi::gui::gl::CShaderProgram
{
public:
	/* kodi::gui::gl::CShaderProgram */
	void OnCompiledAndLinked() override;

	/* uniform and attribute locations */
	GLint uTexture = -1;
	GLint uMode = -1;
	GLint uTexel = -1;
	GLint aPosition = -1;
	GLint aTexcoord = -1;
};

/*
 * Shader of the GPU flame, see resources/shaders/GL/flame_vert.glsl and
 * resources/shaders/GL/flame_frag.glsl, the GLES pair has the same file names. Its
 * uniform and attribute locations are used by the add-on class below when it runs the
 * chained passes, the resolves and the colorize pass of a tick; the pipeline and the rule
 * saying which texture a tap of the stencil must read are documented in the shader and in
 * tools/gs10.c and tools/gsrt.c, the CPU model of the pipeline with its
 * sensitivity table and the harness that compiles these shader files from disk, runs them on
 * a real context and compares them with cpu_flame_update() stage by stage: both pairs are
 * bitwise identical to it now, at 3, 20 and 100 ticks - the ES one needs its lookups to round
 * to the whole byte for that, see the header of the GLES shader.
 */
class ATTR_DLL_LOCAL CFlameShader : public kodi::gui::gl::CShaderProgram
{
public:
	/* kodi::gui::gl::CShaderProgram */
	void OnCompiledAndLinked() override;

	/* uniform and attribute locations, the sampler indices are the ones the add-on binds */
	GLint uField = -1;			/* sampler 0, the texture written by the previous pass */
	GLint uSlot1 = -1;			/* sampler 1, the other slot of the ping-pong */
	GLint uBefore = -1;			/* sampler 2, the state before this chain */
	GLint uSeed = -1;				/* sampler 3, the seed texture */
	GLint uMode = -1;
	GLint uColumn = -1;
	GLint uWindow = -1;
	GLint uLagLo = -1;
	GLint uLagMid = -1;
	GLint uLagHi = -1;
	GLint aPosition = -1;
	GLint aTexcoord = -1;
};

class ATTR_DLL_LOCAL CScreensaver3dclock
  : public kodi::addon::CAddonBase
  , public kodi::addon::CInstanceScreensaver
  , public kodi::gui::gl::CShaderProgram
{
public:
  CScreensaver3dclock();
  ~CScreensaver3dclock() override;

  /* kodi::addon::CInstanceScreensaver */
  bool Start() override;
  void Stop() override;
  void Render() override;

  /* kodi::gui::gl::CShaderProgram */
  void OnCompiledAndLinked() override;
  bool OnEnabled() override;

private:
  /* settings */
  uint32_t m_speed;			/* percent of the original rotation speed */
  bool m_showFlame;
  bool m_showSpheres;
  bool m_showReflections;
  uint32_t m_flameFps;
  uint32_t m_flameBackend;		/* which part generates the field, see FLAME_* */
  uint32_t m_aaMode;			/* post process mode, see AA_* */
  bool m_edgeAA;			/* analytic edge antialiasing of the geometry */

  cpu_ctx_t m_cpu;
  cube_state_t m_cubes[CUBES_COUNT];
  std::vector<vertex_t> m_cubeMesh;
  std::vector<vertex_t> m_cubeReflectionMesh;
  std::vector<vertex_t> m_flameQuadMesh;
  std::vector<vertex_t> m_sphereMesh;
  std::vector<vertex_t> m_postQuadMesh;	/* fullscreen quad of the post process pass */

  GLuint m_vbo;
  GLuint m_flameTex;
  GLuint m_postVbo;			/* vertex buffer of the post process quad */
  GLuint m_faceTex[FACE_CACHE_COUNT] = { 0 };	/* the face textures cache, lazy */
  CPostShader m_postShader;
  CFlameShader m_flameShader;
  flame_gpu_ctx_t m_flameGpu;
  rt_ctx_t m_rt;
  bool m_rtLogged;			/* the reasons of the post process fallbacks are checked on
					   every frame, they are logged once per add-on run */

  /* uniform and attribute locations */
  GLint m_uProjMatrix;
  GLint m_uModelViewMatrix;
  GLint m_uNormalMatrix;
  GLint m_uTexture;
  GLint m_uTexturing;
  GLint m_uLighting;
  GLint m_uEdgeAA;
  GLint m_uLightDirection;
  GLint m_uLightAmbient;
  GLint m_uLightDiffuse;
  GLint m_uGlobalAmbient;
  GLint m_aPosition;
  GLint m_aNormal;
  GLint m_aColor;
  GLint m_aTexcoord;
  GLint m_aBary;

  glm::mat4 m_projMatrix;
  glm::mat4 m_viewMatrix;

  uint64_t m_prevTimeMs;
  uint64_t m_nextFlameMs;
  float m_aspect;			/* aspect the flame quad was built for */
  bool m_glReady;

  void get_settings();
  bool prepare_gl();
  void release_gl();
  /* the face texture of a time value, see FACE_CACHE_COUNT: made on its first use and
   * looked up in the cache on every later one; 0 when the cache can not serve the value */
  GLuint faceTextureFor(uint32_t value);

  void setup_vertex_attributes(void);
  void release_vertex_attributes(void);
  void draw_batch(GLenum mode, const std::vector<vertex_t> &vertices,
      const glm::mat4 &modelView, GLuint texture, bool texturing, bool lighting);

  uint32_t rt_scale(uint32_t mode, uint32_t width, uint32_t height);
  bool ensure_rt(uint32_t width, uint32_t height);
  void release_rt(void);
  void draw_post_pass(const gl_state_t *state, uint32_t mode);

  bool gpu_flame_prepare(void);
  void gpu_flame_release(void);
  void gpu_flame_tick(const gl_state_t *state);
  /* the state of the flame passes is set up once per tick, the passes themselves only
   * move the uniforms, the scissor rectangle and the render target; false when the state
   * could not be applied and the tick has to be skipped */
  bool gpu_flame_setup(void);
  void gpu_flame_teardown(void);
  void gpu_flame_draw(uint32_t mode, GLuint dstFbo, GLuint tex0, GLuint tex1, GLuint tex2,
      int column, int winLo, int winHi, int lagLo, int lagMid, int lagHi);

  void save_gl_state(gl_state_t *state);
  void restore_gl_state(const gl_state_t *state);
};
