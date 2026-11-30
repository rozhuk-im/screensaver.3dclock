/*
 *  Copyright (C) 2002-2020 Naezzhy Petr(Наезжий Пётр) <petn@mail.ru>
 *  Copyright (C) 2020-2026 Rozhuk Ivan <rozhuk.im@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause
 *  See LICENSE.md for more information.
 */

/*
 *  3D Clock screensaver for Kodi.
 *
 *  This is a port of the standalone OpenGL screensaver:
 *  https://github.com/rozhuk-im/3dclock_screensaver
 *
 *  The fixed function OpenGL of the original program is replaced here by the
 *  shader based rendering used by Kodi, everything else stays as close to the
 *  original as possible:
 *    - three cubes with hours, minutes and seconds rotating in front of flame,
 *    - flame field generated on CPU and uploaded as texture,
 *    - digits rendered by FreeType into the cube face textures,
 *    - spheres between cubes.
 *
 *  Scene geometry, flame field and face textures are made by the CPU part,
 *  see src/cpu.h.
 */

#include "Screensaver3dclock.h"

#include <kodi/General.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cstring>
#include <ctime>
#include <time.h>

#ifdef WIN32
#define localtime_r(tp, tm)	(localtime_s(tm, tp) == 0 ? (tm) : nullptr)
#endif

#define CUBE_ROTATION_SPEED	0.006f
#define CUBE_D_Y		0.2f

/* Must match the path inside the add-on, see resources/ */
#define FONT_NAME		"resources/fonts/Roboto-Bold.ttf"

/*
 * Return GLSL shader path, GL_TYPE_STRING is "GL" or "GLES", see kodi/gui/gl/GL.h
 */
#define SHADER_PATH(name)	kodi::addon::GetAddonPath("resources/shaders/" GL_TYPE_STRING "/" name)

static inline uint64_t
get_millisec(void) {
	struct timespec ts;

#if defined(CLOCK_MONOTONIC)
	if (0 != clock_gettime(CLOCK_MONOTONIC, &ts)) {
		ts.tv_sec = 0;
		ts.tv_nsec = 0;
	}
#else
	ts.tv_sec = 0;
	ts.tv_nsec = 0;
#endif

	return ((uint64_t)((ts.tv_sec * 1000) + (ts.tv_nsec / 1000000)));
}

////////////////////////////////////////////////////////////////////////////
//
CScreensaver3dclock::CScreensaver3dclock()
  : m_speed(100)
  , m_showFlame(true)
  , m_showSpheres(true)
  , m_showReflections(false)
  , m_flameFps(30)
  , m_vbo(0)
  , m_flameTex(0)
  , m_uProjMatrix(-1)
  , m_uModelViewMatrix(-1)
  , m_uNormalMatrix(-1)
  , m_uTexture(-1)
  , m_uTexturing(-1)
  , m_uLighting(-1)
  , m_uLightDirection(-1)
  , m_uLightAmbient(-1)
  , m_uLightDiffuse(-1)
  , m_uGlobalAmbient(-1)
  , m_aPosition(-1)
  , m_aNormal(-1)
  , m_aColor(-1)
  , m_aTexcoord(-1)
  , m_projMatrix(glm::mat4(1.0f))
  , m_viewMatrix(glm::mat4(1.0f))
  , m_prevTimeMs(0)
  , m_nextFlameMs(0)
  , m_glReady(false) {

	m_cpu = cpu_ctx_t{};
	memset(&m_cubes, 0x00, sizeof(m_cubes));
	get_settings();
}

CScreensaver3dclock::~CScreensaver3dclock() {
}

void
CScreensaver3dclock::get_settings() {

	m_speed = kodi::addon::GetSettingInt("speed");
	m_showFlame = kodi::addon::GetSettingBoolean("flame");
	m_showSpheres = kodi::addon::GetSettingBoolean("spheres");
	m_showReflections = kodi::addon::GetSettingBoolean("reflections");
	m_flameFps = kodi::addon::GetSettingInt("flame_fps");

	if (0 == m_speed)
		m_speed = 100;
	if (0 == m_flameFps)
		m_flameFps = 30;

	kodi::Log(ADDON_LOG_DEBUG, "%s: speed: %u%% flame: %s flame fps: %u spheres: %s reflections: %s",
		__func__, m_speed, m_showFlame ? "yes" : "no", m_flameFps, m_showSpheres ? "yes" : "no",
		m_showReflections ? "yes" : "no");
}

bool
CScreensaver3dclock::prepare_gl() {

	cpu_init(&m_cpu);

	if (!cpu_glyphs_collect(&m_cpu, kodi::addon::GetAddonPath(FONT_NAME).c_str()))
		return (false);

	cpu_build_cube_mesh(m_cubeMesh);
	cpu_build_cube_reflection_mesh(m_cubeReflectionMesh);
	cpu_build_sphere_mesh(m_sphereMesh);
	cpu_build_flame_quad(m_flameQuadMesh,
		(Height() > 0) ? ((float)Width() / (float)Height()) : 1.0f);

	/* Vertex buffer, big enough for the largest batch */
	if (0 == m_vbo)
		glGenBuffers(1, &m_vbo);

	/* Textures */
	glEnable(GL_TEXTURE_2D);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

	if (0 == m_flameTex)
		glGenTextures(1, &m_flameTex);
	glBindTexture(GL_TEXTURE_2D, m_flameTex);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, FLAME_WIDTH, FLAME_HEIGHT, 0, GL_RGB,
		GL_UNSIGNED_BYTE, m_cpu.flameBuf.data());

	for (size_t i = 0; i < CUBES_COUNT; i ++) {
		if (0 == m_cubes[i].texture)
			glGenTextures(1, &m_cubes[i].texture);
		glBindTexture(GL_TEXTURE_2D, m_cubes[i].texture);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		cpu_face_compose(&m_cpu, 0); /* fill texture with something valid */
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BITMAP_WIDTH, BITMAP_HEIGHT, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, m_cpu.faceBuf.data());
	}

	glBindTexture(GL_TEXTURE_2D, 0);

	return (true);
}

void
CScreensaver3dclock::release_gl() {

	glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
	if (0 != m_vbo) {
		glDeleteBuffers(1, &m_vbo);
		m_vbo = 0;
	}
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	if (0 != m_flameTex) {
		glDeleteTextures(1, &m_flameTex);
		m_flameTex = 0;
	}
	for (size_t i = 0; i < CUBES_COUNT; i ++) {
		if (0 != m_cubes[i].texture) {
			glDeleteTextures(1, &m_cubes[i].texture);
			m_cubes[i].texture = 0;
		}
	}

	glBindTexture(GL_TEXTURE_2D, 0);

	m_cubeMesh.clear();
	m_cubeReflectionMesh.clear();
	m_flameQuadMesh.clear();
	m_sphereMesh.clear();
}

void
CScreensaver3dclock::setup_vertex_attributes(void) {

	glEnableVertexAttribArray(m_aPosition);
	glEnableVertexAttribArray(m_aNormal);
	glEnableVertexAttribArray(m_aColor);
	glEnableVertexAttribArray(m_aTexcoord);

	glVertexAttribPointer(m_aPosition, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, pos)));
	glVertexAttribPointer(m_aNormal, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, normal)));
	glVertexAttribPointer(m_aColor, 4, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, color)));
	glVertexAttribPointer(m_aTexcoord, 2, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, tex)));
}

void
CScreensaver3dclock::release_vertex_attributes(void) {

	glDisableVertexAttribArray(m_aTexcoord);
	glDisableVertexAttribArray(m_aColor);
	glDisableVertexAttribArray(m_aNormal);
	glDisableVertexAttribArray(m_aPosition);
}

/*
 * Draw one batch of vertices with the given modelview matrix and texture.
 * Replaces fixed function drawing of the original program.
 */
void
CScreensaver3dclock::draw_batch(GLenum mode, const std::vector<vertex_t> &vertices,
    const glm::mat4 &modelView, GLuint texture, bool texturing, bool lighting) {

	if (vertices.empty() || 0 == m_vbo)
		return;

	glUniformMatrix4fv(m_uProjMatrix, 1, GL_FALSE, glm::value_ptr(m_projMatrix));
	glUniformMatrix4fv(m_uModelViewMatrix, 1, GL_FALSE, glm::value_ptr(modelView));
	glUniformMatrix3fv(m_uNormalMatrix, 1, GL_FALSE, glm::value_ptr(glm::mat3(modelView)));
	glUniform1i(m_uTexturing, (texturing) ? 1 : 0);
	glUniform1i(m_uLighting, (lighting) ? 1 : 0);

	glBindTexture(GL_TEXTURE_2D, texture);

	glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(vertices.size() * sizeof(vertex_t)),
		vertices.data(), GL_DYNAMIC_DRAW);

	setup_vertex_attributes();
	glDrawArrays(mode, 0, (GLsizei)vertices.size());
	release_vertex_attributes();

	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void
CScreensaver3dclock::save_gl_state(gl_state_t *state) {

	glGetIntegerv(GL_VIEWPORT, &state->viewport[0]);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &state->activeTexture);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &state->textureBinding2D);
	glGetIntegerv(GL_BLEND_SRC_RGB, &state->blendSrcRGB);
	glGetIntegerv(GL_BLEND_DST_RGB, &state->blendDstRGB);
	glGetIntegerv(GL_DEPTH_FUNC, &state->depthFunc);
	state->blend = (glIsEnabled(GL_BLEND) != GL_FALSE);
	state->depthTest = (glIsEnabled(GL_DEPTH_TEST) != GL_FALSE);
	state->cullFace = (glIsEnabled(GL_CULL_FACE) != GL_FALSE);
#if HAS_GL
	state->texture2DEnabled = (glIsEnabled(GL_TEXTURE_2D) != GL_FALSE);
#else
	state->texture2DEnabled = true;
#endif
}

void
CScreensaver3dclock::restore_gl_state(const gl_state_t *state) {

	glBindBuffer(GL_ARRAY_BUFFER, 0);

	glBlendFunc(state->blendSrcRGB, state->blendDstRGB);
	if (state->blend)
		glEnable(GL_BLEND);
	else
		glDisable(GL_BLEND);

	glDepthFunc(state->depthFunc);
	if (state->depthTest)
		glEnable(GL_DEPTH_TEST);
	else
		glDisable(GL_DEPTH_TEST);

	if (state->cullFace)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);

	glBindTexture(GL_TEXTURE_2D, (GLuint)state->textureBinding2D);

#if HAS_GL
	if (state->texture2DEnabled)
		glEnable(GL_TEXTURE_2D);
	else
		glDisable(GL_TEXTURE_2D);
#endif

	glActiveTexture((GLenum)(GL_TEXTURE0 + state->activeTexture));
	glViewport(state->viewport[0], state->viewport[1], state->viewport[2], state->viewport[3]);
}

////////////////////////////////////////////////////////////////////////////
// kodi::gui::gl::CShaderProgram

void
CScreensaver3dclock::OnCompiledAndLinked() {

	m_uProjMatrix = glGetUniformLocation(ProgramHandle(), "u_projectionMatrix");
	m_uModelViewMatrix = glGetUniformLocation(ProgramHandle(), "u_modelViewMatrix");
	m_uNormalMatrix = glGetUniformLocation(ProgramHandle(), "u_normalMatrix");
	m_uTexture = glGetUniformLocation(ProgramHandle(), "u_texture");
	m_uTexturing = glGetUniformLocation(ProgramHandle(), "u_texturing");
	m_uLighting = glGetUniformLocation(ProgramHandle(), "u_lighting");
	m_uLightDirection = glGetUniformLocation(ProgramHandle(), "u_lightDirection");
	m_uLightAmbient = glGetUniformLocation(ProgramHandle(), "u_lightAmbient");
	m_uLightDiffuse = glGetUniformLocation(ProgramHandle(), "u_lightDiffuse");
	m_uGlobalAmbient = glGetUniformLocation(ProgramHandle(), "u_globalAmbient");
	m_aPosition = glGetAttribLocation(ProgramHandle(), "a_position");
	m_aNormal = glGetAttribLocation(ProgramHandle(), "a_normal");
	m_aColor = glGetAttribLocation(ProgramHandle(), "a_color");
	m_aTexcoord = glGetAttribLocation(ProgramHandle(), "a_texcoord");
}

bool
CScreensaver3dclock::OnEnabled() {

	if (m_aPosition < 0 || m_aNormal < 0 || m_aColor < 0 || m_aTexcoord < 0)
		return (false);

	/* Light and sampler parameters, fixed function equivalents of the original */
	glUniform1i(m_uTexture, 0);
	glUniform3fv(m_uLightDirection, 1, light0Direction);
	glUniform3fv(m_uLightAmbient, 1, light0Ambient);
	glUniform3fv(m_uLightDiffuse, 1, light0Diffuse);
	glUniform3fv(m_uGlobalAmbient, 1, lightGlobalAmbient);

	return (true);
}

////////////////////////////////////////////////////////////////////////////
// kodi::addon::CInstanceScreensaver

bool
CScreensaver3dclock::Start() {

	if (!LoadShaderFiles(SHADER_PATH("vert.glsl"), SHADER_PATH("frag.glsl"))) {
		kodi::Log(ADDON_LOG_ERROR, "%s: failed to load GL shaders", __func__);
		return (false);
	}
	if (!CompileAndLink()) {
		kodi::Log(ADDON_LOG_ERROR, "%s: failed to compile and link GL shaders", __func__);
		return (false);
	}

	if (!prepare_gl()) {
		kodi::Log(ADDON_LOG_ERROR, "%s: failed to prepare GL resources", __func__);
		return (false);
	}

	/* Cubes init, see cube_init() of the original program */
	cpu_rng_seed(&m_cpu, (uint32_t)time(NULL));
	for (size_t i = 0; i < CUBES_COUNT; i ++) {
		m_cubes[i].digit = ~((uint32_t)0);
		m_cubes[i].x = cube_x[i];
		m_cubes[i].y = 0.0f;
		m_cubes[i].d_y = CUBE_D_Y;
		/* Getting start random rotation angles for cubes. */
		m_cubes[i].angle_x = (float)cpu_rand_val(&m_cpu, 360);
		m_cubes[i].angle_y = (float)cpu_rand_val(&m_cpu, 60);
	}

	m_prevTimeMs = get_millisec();
	m_nextFlameMs = 0;
	m_glReady = true;

	return (true);
}

void
CScreensaver3dclock::Stop() {

	m_glReady = false;
	release_gl();
}

void
CScreensaver3dclock::Render() {
	static const glm::mat4 identity(1.0f);
	gl_state_t state;
	const uint64_t cur_time_ms = get_millisec();
	const float aspect = (Height() > 0) ? ((float)Width() / (float)Height()) : 1.0f;
	time_t rawtime;
	struct tm tminfo;
	uint32_t time_val[CUBES_COUNT];
	float rotation_delta;
	glm::mat4 modelView;
	size_t i;

	if (!m_glReady)
		return;

	save_gl_state(&state);

	/************************* Render to texture *******************/
	/* Flame updating, throttled to the configured fps. The field is generated when
	 * the flame is shown or when the flame reflections are shown, the reflections
	 * read this texture too. */
	if ((m_showFlame || m_showReflections) && cur_time_ms >= m_nextFlameMs) {
		cpu_flame_update(&m_cpu);
		glBindTexture(GL_TEXTURE_2D, m_flameTex);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FLAME_WIDTH, FLAME_HEIGHT, GL_RGB,
			GL_UNSIGNED_BYTE, m_cpu.flameBuf.data());
		m_nextFlameMs = cur_time_ms + (uint64_t)(1000 / m_flameFps);
	}

	/*********************** Render to screen **********************/
	/* Create framing digits on edges textures. */
	time(&rawtime);
	localtime_r(&rawtime, &tminfo);
	time_val[0] = (uint32_t)tminfo.tm_hour;
	time_val[1] = (uint32_t)tminfo.tm_min;
	time_val[2] = (uint32_t)tminfo.tm_sec;
	/* Rotations calculation. */
	rotation_delta = CUBE_ROTATION_SPEED * (float)(cur_time_ms - m_prevTimeMs)
		* ((float)m_speed / 100.0f);
	m_prevTimeMs = cur_time_ms;

	for (i = 0; i < CUBES_COUNT; i ++) {
		if (time_val[i] != m_cubes[i].digit) {
			m_cubes[i].digit = time_val[i];
			cpu_face_compose(&m_cpu, time_val[i]);
			glBindTexture(GL_TEXTURE_2D, m_cubes[i].texture);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, BITMAP_WIDTH, BITMAP_HEIGHT, GL_RGBA,
				GL_UNSIGNED_BYTE, m_cpu.faceBuf.data());
		}
		/* see cube_update() of the original program */
		m_cubes[i].angle_x += rotation_delta;
		if (m_cubes[i].angle_x > 360.0f) {
			m_cubes[i].angle_x = 0.0f;
		}
		m_cubes[i].angle_y += m_cubes[i].d_y;
		if (m_cubes[i].angle_y > 60.0f || m_cubes[i].angle_y < -60.0f) {
			m_cubes[i].d_y = -m_cubes[i].d_y;
		}
	}

	/* gluPerspective(50, aspect, 0.5, 500) and the modelview left as identity:
	 * the glLoadIdentity() right after its gluLookAt() cancels the look at, so
	 * the eye of the original program stays at the origin. */
	m_projMatrix = glm::perspective(glm::radians(CAMERA_FOV_DEG), aspect, CAMERA_NEAR, CAMERA_FAR);
	m_viewMatrix = glm::mat4(1.0f);

	EnableShader();

	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	/* the original program sets the viewport to the whole window before drawing,
	 * in Kodi it is the whole screen - do the same, the state is restored back
	 * at the end of Render() */
	glViewport(0, 0, (GLsizei)Width(), (GLsizei)Height());

	glEnable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE);

	/* Drawing flame quad */
	if (m_showFlame) {
		modelView = m_viewMatrix * glm::translate(identity, glm::vec3(0.0f, 0.0f, -10.0f));
		draw_batch(GL_TRIANGLES, m_flameQuadMesh, modelView, m_flameTex, true, false);
	}

	/* Drawing time cubes. */
	glDisable(GL_DEPTH_TEST);	/* the original keeps the depth test disabled for the
					   cubes, so the semi transparent faces are blended
					   with the faces behind them */
	for (i = 0; i < CUBES_COUNT; i ++) {
		modelView = glm::translate(m_viewMatrix,
			glm::vec3(m_cubes[i].x, m_cubes[i].y, range_z));
		modelView = glm::rotate(modelView, glm::radians(m_cubes[i].angle_y),
			glm::vec3(1.0f, 0.0f, 0.0f));
		modelView = glm::rotate(modelView, glm::radians(m_cubes[i].angle_x),
			glm::vec3(0.0f, 1.0f, 0.0f));
		draw_batch(GL_TRIANGLES, m_cubeMesh, modelView, m_cubes[i].texture, true, true);
	}

	/* Drawing flame reflections on cube edges, the '#if 0' block of the original
	 * program: the cubes are drawn once more with the same geometry and the same
	 * rotations, but textured with a small area of the flame texture and with the
	 * reflection color, so the flame shows through the cube faces. */
	if (m_showReflections) {
		for (i = 0; i < CUBES_COUNT; i ++) {
			modelView = glm::translate(m_viewMatrix,
				glm::vec3(m_cubes[i].x, m_cubes[i].y, range_z));
			modelView = glm::rotate(modelView, glm::radians(m_cubes[i].angle_y),
				glm::vec3(1.0f, 0.0f, 0.0f));
			modelView = glm::rotate(modelView, glm::radians(m_cubes[i].angle_x),
				glm::vec3(0.0f, 1.0f, 0.0f));
			draw_batch(GL_TRIANGLES, m_cubeReflectionMesh, modelView, m_flameTex, true, true);
		}
	}

	/* Drawing spheres between cubes. */
	if (m_showSpheres) {
		glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST);	/* as in the original, enabled only for the spheres */
		for (i = 0; i < nitems(sphere_x); i ++) {
			modelView = glm::translate(m_viewMatrix,
				glm::vec3(sphere_x[i], sphere_y[i], range_z));
			draw_batch(GL_TRIANGLES, m_sphereMesh, modelView, 0, false, true);
		}
	}

	DisableShader();
	restore_gl_state(&state);
}

ADDONCREATOR(CScreensaver3dclock);
