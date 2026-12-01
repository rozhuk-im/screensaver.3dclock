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
  , m_aaMode(AA_OFF)
  , m_edgeAA(false)
  , m_vbo(0)
  , m_flameTex(0)
  , m_postVbo(0)
  , m_rtLogged(false)
  , m_uProjMatrix(-1)
  , m_uModelViewMatrix(-1)
  , m_uNormalMatrix(-1)
  , m_uTexture(-1)
  , m_uTexturing(-1)
  , m_uLighting(-1)
  , m_uEdgeAA(-1)
  , m_uLightDirection(-1)
  , m_uLightAmbient(-1)
  , m_uLightDiffuse(-1)
  , m_uGlobalAmbient(-1)
  , m_aPosition(-1)
  , m_aNormal(-1)
  , m_aColor(-1)
  , m_aTexcoord(-1)
  , m_aBary(-1)
  , m_projMatrix(glm::mat4(1.0f))
  , m_viewMatrix(glm::mat4(1.0f))
  , m_prevTimeMs(0)
  , m_nextFlameMs(0)
  , m_aspect(1.0f)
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
	m_aaMode = kodi::addon::GetSettingInt("antialiasing");
	m_edgeAA = kodi::addon::GetSettingBoolean("edge_aa");

	if (0 == m_speed)
		m_speed = 100;
	if (0 == m_flameFps)
		m_flameFps = 30;
	if (m_aaMode > AA_SSAA2X)
		m_aaMode = AA_OFF;	/* a damaged settings file should not break the scene */

	kodi::Log(ADDON_LOG_DEBUG, "%s: speed: %u%% flame: %s flame fps: %u spheres: %s reflections: %s antialiasing: %u edge aa: %s",
		__func__, m_speed, m_showFlame ? "yes" : "no", m_flameFps, m_showSpheres ? "yes" : "no",
		m_showReflections ? "yes" : "no", m_aaMode, m_edgeAA ? "yes" : "no");
}

bool
CScreensaver3dclock::prepare_gl() {

	cpu_init(&m_cpu);

	if (!cpu_glyphs_collect(&m_cpu, kodi::addon::GetAddonPath(FONT_NAME).c_str()))
		return (false);

	cpu_build_cube_mesh(m_cubeMesh);
	cpu_build_cube_reflection_mesh(m_cubeReflectionMesh);
	cpu_build_sphere_mesh(m_sphereMesh);
	m_aspect = (Height() > 0) ? ((float)Width() / (float)Height()) : 1.0f;
	cpu_build_flame_quad(m_flameQuadMesh, m_aspect);
	cpu_build_post_quad(m_postQuadMesh);

	/* Vertex buffer, big enough for the largest batch */
	if (0 == m_vbo)
		glGenBuffers(1, &m_vbo);

	/* Vertex buffer of the fullscreen quad of the post process pass, it is uploaded
	 * once and is not part of the per batch uploads of draw_batch() */
	if (0 == m_postVbo && !m_postQuadMesh.empty()) {
		glGenBuffers(1, &m_postVbo);
		glBindBuffer(GL_ARRAY_BUFFER, m_postVbo);
		glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m_postQuadMesh.size() * sizeof(vertex_t)),
			m_postQuadMesh.data(), GL_STATIC_DRAW);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
	}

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

	glBindBuffer(GL_ARRAY_BUFFER, m_postVbo);
	if (0 != m_postVbo) {
		glDeleteBuffers(1, &m_postVbo);
		m_postVbo = 0;
	}
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	release_rt();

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
	m_postQuadMesh.clear();
}

void
CScreensaver3dclock::setup_vertex_attributes(void) {

	glEnableVertexAttribArray(m_aPosition);
	glEnableVertexAttribArray(m_aNormal);
	glEnableVertexAttribArray(m_aColor);
	glEnableVertexAttribArray(m_aTexcoord);
	if (m_aBary >= 0)
		glEnableVertexAttribArray(m_aBary);

	glVertexAttribPointer(m_aPosition, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, pos)));
	glVertexAttribPointer(m_aNormal, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, normal)));
	glVertexAttribPointer(m_aColor, 4, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, color)));
	glVertexAttribPointer(m_aTexcoord, 2, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
		BUFFER_OFFSET(offsetof(vertex_t, tex)));
	if (m_aBary >= 0)
		glVertexAttribPointer(m_aBary, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
			BUFFER_OFFSET(offsetof(vertex_t, bary)));
}

void
CScreensaver3dclock::release_vertex_attributes(void) {

	if (m_aBary >= 0)
		glDisableVertexAttribArray(m_aBary);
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
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &state->framebufferBinding);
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
	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)state->framebufferBinding);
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
	m_uEdgeAA = glGetUniformLocation(ProgramHandle(), "u_edge_aa");
	m_uLightDirection = glGetUniformLocation(ProgramHandle(), "u_lightDirection");
	m_uLightAmbient = glGetUniformLocation(ProgramHandle(), "u_lightAmbient");
	m_uLightDiffuse = glGetUniformLocation(ProgramHandle(), "u_lightDiffuse");
	m_uGlobalAmbient = glGetUniformLocation(ProgramHandle(), "u_globalAmbient");
	m_aPosition = glGetAttribLocation(ProgramHandle(), "a_position");
	m_aNormal = glGetAttribLocation(ProgramHandle(), "a_normal");
	m_aColor = glGetAttribLocation(ProgramHandle(), "a_color");
	m_aTexcoord = glGetAttribLocation(ProgramHandle(), "a_texcoord");
	m_aBary = glGetAttribLocation(ProgramHandle(), "a_bary");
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

	/* analytic edge antialiasing, see edge_coverage() of the shaders; the location is
	 * -1 when the shader was compiled without GL_OES_standard_derivatives */
	if (m_uEdgeAA >= 0)
		glUniform1i(m_uEdgeAA, (m_edgeAA) ? 1 : 0);

	return (true);
}

////////////////////////////////////////////////////////////////////////////
// kodi::addon::CInstanceScreensaver

bool
CScreensaver3dclock::Start() {

	m_rtLogged = false;	/* the reasons below are checked on every frame, logged once per run */

	if (!LoadShaderFiles(SHADER_PATH("vert.glsl"), SHADER_PATH("frag.glsl"))) {
		kodi::Log(ADDON_LOG_ERROR, "%s: failed to load GL shaders", __func__);
		return (false);
	}
	if (!CompileAndLink()) {
		kodi::Log(ADDON_LOG_ERROR, "%s: failed to compile and link GL shaders", __func__);
		return (false);
	}

	/* the shader of the post process pass is only needed when the post process pass is
	 * used; when it can not be compiled the scene is drawn without it */
	if (AA_OFF != m_aaMode) {
		if (!m_postShader.LoadShaderFiles(SHADER_PATH("post_vert.glsl"), SHADER_PATH("post_frag.glsl"))
			|| !m_postShader.CompileAndLink()) {
			kodi::Log(ADDON_LOG_INFO, "%s: failed to load the post process shader, antialiasing"
				" is disabled", __func__);
			m_aaMode = AA_OFF;
		}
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
	uint32_t scale = 1;
	uint32_t postMode = POST_MODE_COPY;
	bool usePost = false;
	size_t i;

	if (!m_glReady)
		return;

	save_gl_state(&state);

	/*
	 * Post process modes are mutually exclusive, they only decide what the render target
	 * of the scene is: FXAA reads a target of the screen size, supersampling a double
	 * sized one, and the copy mode is used when the renderer can not do what was asked
	 * for. The render system of Kodi creates its own framebuffer without multisample
	 * buffers, so MSAA is not possible on it. The analytic edge antialiasing is not part
	 * of this choice: it is done in the shaders of the scene and works on top of all
	 * modes, including on the direct path without a render target.
	 *
	 * The state of Kodi is saved before the render target is created, ensure_rt() binds
	 * textures and framebuffers itself and the post process pass has to be drawn into
	 * the framebuffer of Kodi, not into the render target.
	 */
	if (AA_OFF != m_aaMode) {
		scale = rt_scale(m_aaMode, Width(), Height());
		postMode = (AA_SSAA2X == m_aaMode && 1 < scale) ? POST_MODE_BOX2X : POST_MODE_FXAA;
		usePost = ensure_rt(Width() * scale, Height() * scale);
	}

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

	/* the geometry of the flame quad depends on the aspect, it is built once on the
	 * start and rebuilt here when the resolution changed */
	if (aspect != m_aspect) {
		m_aspect = aspect;
		cpu_build_flame_quad(m_flameQuadMesh, m_aspect);
	}

	EnableShader();

	/* the original program sets the viewport to the whole window before drawing,
	 * in Kodi it is the whole screen - do the same, the state is restored back
	 * at the end of Render(); when a post process pass is used, the whole render
	 * target is drawn into */
	if (usePost) {
		glBindFramebuffer(GL_FRAMEBUFFER, m_rt.fbo);
		glViewport(0, 0, (GLsizei)m_rt.width, (GLsizei)m_rt.height);
	} else {
		glViewport(0, 0, (GLsizei)Width(), (GLsizei)Height());
	}

	/* the clear belongs after the framebuffer binding: with a post process pass the
	 * scene is drawn into the render target, and it is that target which has to be
	 * cleared here, not the framebuffer of Kodi */
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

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

	if (usePost)
		draw_post_pass(&state, postMode);

	restore_gl_state(&state);
}

/*
 * Largest supersampling factor which fits into the limits of the renderer, 1 when the
 * mode does not need a bigger target or when the bigger target does not fit into the
 * maximum texture or renderbuffer size.
 */
uint32_t
CScreensaver3dclock::rt_scale(uint32_t mode, uint32_t width, uint32_t height) {
	GLint maxTex = 0;
	GLint maxRb = 0;

	if (AA_SSAA2X != mode || 0 == width || 0 == height)
		return (1);

	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
	glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRb);
	if ((GLint)(width * 2) > maxTex || (GLint)(height * 2) > maxTex
		|| (GLint)(width * 2) > maxRb || (GLint)(height * 2) > maxRb) {
		/* the size is checked on every frame, report it once per run */
		if (!m_rtLogged) {
			m_rtLogged = true;
			kodi::Log(ADDON_LOG_INFO, "%s: %ux%u does not fit into the maximum texture size (%d)"
				" or the maximum renderbuffer size (%d), using FXAA instead",
				__func__, width * 2, height * 2, maxTex, maxRb);
		}
		return (1);
	}

	return (2);
}

/*
 * Create the offscreen render target of the post process pass, recreate it when its
 * size changed. Returns false when the target can not be used, the scene is drawn
 * directly into the framebuffer of Kodi in that case.
 */
bool
CScreensaver3dclock::ensure_rt(uint32_t width, uint32_t height) {
	/* GL 3.0 and OpenGL ES 3.0 do not filter textures with an unsized internal format */
#if defined(HAS_GL) || (defined(HAS_GLES) && HAS_GLES >= 3)
	const GLuint internalFormat = GL_RGBA8;
#else
	const GLuint internalFormat = GL_RGBA;
#endif
	/* OpenGL ES 2.0 guarantees only the 16 bit depth renderbuffer */
#if defined(HAS_GL)
	const GLuint depthFormat = GL_DEPTH_COMPONENT24;
#else
	const GLuint depthFormat = GL_DEPTH_COMPONENT16;
#endif
	GLint maxTex = 0;

	if (0 == width || 0 == height)
		return (false);

	if (0 != m_rt.fbo && width == m_rt.width && height == m_rt.height)
		return (true);

	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
	if ((GLint)width > maxTex || (GLint)height > maxTex) {
		/* the size is checked on every frame, report it once per run */
		if (!m_rtLogged) {
			m_rtLogged = true;
			kodi::Log(ADDON_LOG_INFO, "%s: %ux%u does not fit into the maximum texture size (%d)",
				__func__, width, height, maxTex);
		}
		return (false);
	}

	release_rt();

	/* the color attachment is sampled by the post process shader */
	glGenTextures(1, &m_rt.colorTex);
	glBindTexture(GL_TEXTURE_2D, m_rt.colorTex);
	glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, (GLsizei)width, (GLsizei)height, 0,
		GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glGenRenderbuffers(1, &m_rt.depthRb);
	glBindRenderbuffer(GL_RENDERBUFFER, m_rt.depthRb);
	glRenderbufferStorage(GL_RENDERBUFFER, depthFormat, (GLsizei)width, (GLsizei)height);

	glGenFramebuffers(1, &m_rt.fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, m_rt.fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
		m_rt.colorTex, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
		m_rt.depthRb);

	if (GL_FRAMEBUFFER_COMPLETE != glCheckFramebufferStatus(GL_FRAMEBUFFER)) {
		/* the status is checked on every frame, report it once per run */
		if (!m_rtLogged) {
			m_rtLogged = true;
			kodi::Log(ADDON_LOG_INFO, "%s: the render target %ux%u is not complete, post process"
				" is disabled", __func__, width, height);
		}
		release_rt();
		return (false);
	}

	m_rt.width = width;
	m_rt.height = height;
	kodi::Log(ADDON_LOG_DEBUG, "%s: render target %ux%u created", __func__, width, height);

	return (true);
}

void
CScreensaver3dclock::release_rt(void) {

	if (0 != m_rt.fbo) {
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glDeleteFramebuffers(1, &m_rt.fbo);
		m_rt.fbo = 0;
	}
	if (0 != m_rt.colorTex) {
		glBindTexture(GL_TEXTURE_2D, 0);
		glDeleteTextures(1, &m_rt.colorTex);
		m_rt.colorTex = 0;
	}
	if (0 != m_rt.depthRb) {
		glBindRenderbuffer(GL_RENDERBUFFER, 0);
		glDeleteRenderbuffers(1, &m_rt.depthRb);
		m_rt.depthRb = 0;
	}
	m_rt.width = 0;
	m_rt.height = 0;
}

/*
 * Draw the fullscreen quad with the result of the render target into the framebuffer
 * of Kodi. The FXAA and the copy pass keep the alpha channel as it is: Kodi composites
 * the screensaver dialog with it. The 2x box filter averages it too, the alpha of the
 * source pixel is part of the supersampled result there.
 */
void
CScreensaver3dclock::draw_post_pass(const gl_state_t *state, uint32_t mode) {

	if (0 == m_rt.fbo || 0 == m_postVbo || !m_postShader.ShaderOK())
		return;

	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)state->framebufferBinding);
	glViewport(state->viewport[0], state->viewport[1], state->viewport[2],
		state->viewport[3]);

	/* the pass writes every pixel, it must not be blended with what is already in the
	 * framebuffer, the state of Kodi is restored at the end of Render() */
	glDisable(GL_BLEND);
	/* the quad is drawn at the middle of the depth range and must not be tested
	 * against the depths the spheres wrote into the render target */
	glDisable(GL_DEPTH_TEST);

	if (!m_postShader.EnableShader())
		return;

	glUniform1i(m_postShader.uTexture, 0);
	glUniform1i(m_postShader.uMode, (GLint)mode);
	glUniform2f(m_postShader.uTexel, 1.0f / (float)m_rt.width, 1.0f / (float)m_rt.height);

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, m_rt.colorTex);
	glBindBuffer(GL_ARRAY_BUFFER, m_postVbo);

	if (m_postShader.aPosition >= 0) {
		glEnableVertexAttribArray(m_postShader.aPosition);
		glVertexAttribPointer(m_postShader.aPosition, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
			BUFFER_OFFSET(offsetof(vertex_t, pos)));
	}
	if (m_postShader.aTexcoord >= 0) {
		glEnableVertexAttribArray(m_postShader.aTexcoord);
		glVertexAttribPointer(m_postShader.aTexcoord, 2, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
			BUFFER_OFFSET(offsetof(vertex_t, tex)));
	}

	glDrawArrays(GL_TRIANGLES, 0, 6);

	if (m_postShader.aTexcoord >= 0)
		glDisableVertexAttribArray(m_postShader.aTexcoord);
	if (m_postShader.aPosition >= 0)
		glDisableVertexAttribArray(m_postShader.aPosition);

	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindTexture(GL_TEXTURE_2D, 0);

	m_postShader.DisableShader();
}

////////////////////////////////////////////////////////////////////////////
// kodi::gui::gl::CShaderProgram of the post process pass

void
CPostShader::OnCompiledAndLinked() {

	uTexture = glGetUniformLocation(ProgramHandle(), "u_texture");
	uMode = glGetUniformLocation(ProgramHandle(), "u_mode");
	uTexel = glGetUniformLocation(ProgramHandle(), "u_texel");
	aPosition = glGetAttribLocation(ProgramHandle(), "a_position");
	aTexcoord = glGetAttribLocation(ProgramHandle(), "a_texcoord");
}

ADDONCREATOR(CScreensaver3dclock);
