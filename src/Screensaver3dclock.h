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

/* Cube with the face texture, one cube per time value */
typedef struct cube_state_s {
	uint32_t digit;
	GLuint texture;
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
  CPostShader m_postShader;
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

  void setup_vertex_attributes(void);
  void release_vertex_attributes(void);
  void draw_batch(GLenum mode, const std::vector<vertex_t> &vertices,
      const glm::mat4 &modelView, GLuint texture, bool texturing, bool lighting);

  uint32_t rt_scale(uint32_t mode, uint32_t width, uint32_t height);
  bool ensure_rt(uint32_t width, uint32_t height);
  void release_rt(void);
  void draw_post_pass(const gl_state_t *state, uint32_t mode);

  void save_gl_state(gl_state_t *state);
  void restore_gl_state(const gl_state_t *state);
};
