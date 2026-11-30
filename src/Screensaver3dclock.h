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
	bool blend;
	bool depthTest;
	bool cullFace;
	bool texture2DEnabled;
} gl_state_t;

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

  cpu_ctx_t m_cpu;
  cube_state_t m_cubes[CUBES_COUNT];
  std::vector<vertex_t> m_cubeMesh;
  std::vector<vertex_t> m_cubeReflectionMesh;
  std::vector<vertex_t> m_flameQuadMesh;
  std::vector<vertex_t> m_sphereMesh;

  GLuint m_vbo;
  GLuint m_flameTex;

  /* uniform and attribute locations */
  GLint m_uProjMatrix;
  GLint m_uModelViewMatrix;
  GLint m_uNormalMatrix;
  GLint m_uTexture;
  GLint m_uTexturing;
  GLint m_uLighting;
  GLint m_uLightDirection;
  GLint m_uLightAmbient;
  GLint m_uLightDiffuse;
  GLint m_uGlobalAmbient;
  GLint m_aPosition;
  GLint m_aNormal;
  GLint m_aColor;
  GLint m_aTexcoord;

  glm::mat4 m_projMatrix;
  glm::mat4 m_viewMatrix;

  uint64_t m_prevTimeMs;
  uint64_t m_nextFlameMs;
  bool m_glReady;

  void get_settings();
  bool prepare_gl();
  void release_gl();

  void setup_vertex_attributes(void);
  void release_vertex_attributes(void);
  void draw_batch(GLenum mode, const std::vector<vertex_t> &vertices,
      const glm::mat4 &modelView, GLuint texture, bool texturing, bool lighting);

  void save_gl_state(gl_state_t *state);
  void restore_gl_state(const gl_state_t *state);
};
