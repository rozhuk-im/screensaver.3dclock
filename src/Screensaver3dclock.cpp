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
 *    - digits rendered by FreeType into the cube face textures, one texture per time
 *      value, made on its first use and cached from then on, see FACE_CACHE_COUNT,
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
  , m_flameBackend(FLAME_CPU)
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
	m_flameGpu = flame_gpu_ctx_t{};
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
	m_flameBackend = kodi::addon::GetSettingInt("flame_backend");
	m_aaMode = kodi::addon::GetSettingInt("antialiasing");
	m_edgeAA = kodi::addon::GetSettingBoolean("edge_aa");

	if (0 == m_speed)
		m_speed = 100;
	if (0 == m_flameFps)
		m_flameFps = 30;
	if (m_flameBackend > FLAME_GPU)
		m_flameBackend = FLAME_CPU;	/* a damaged settings file should not break the scene */
	if (m_aaMode > AA_SSAA2X)
		m_aaMode = AA_OFF;	/* a damaged settings file should not break the scene */

	kodi::Log(ADDON_LOG_DEBUG, "%s: speed: %u%% flame: %s flame fps: %u flame implementation: %s"
		" spheres: %s reflections: %s antialiasing: %u edge aa: %s",
		__func__, m_speed, m_showFlame ? "yes" : "no", m_flameFps,
		(FLAME_GPU == m_flameBackend) ? "gpu" : "cpu", m_showSpheres ? "yes" : "no",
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

	/* the GPU flame needs its textures, the CPU path needs none of them; when the
	 * GPU resources can not be created the field is generated on CPU as usual */
	if (FLAME_GPU == m_flameBackend && 0 == m_flameGpu.stateFbo[0]) {
		if (!gpu_flame_prepare()) {
			kodi::Log(ADDON_LOG_INFO, "%s: failed to prepare the GPU flame resources,"
				" the flame is generated on CPU", __func__);
			m_flameBackend = FLAME_CPU;
		}
	}

	glEnable(GL_TEXTURE_2D);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

	if (FLAME_CPU == m_flameBackend) {
		if (0 == m_flameTex)
			glGenTextures(1, &m_flameTex);
		glBindTexture(GL_TEXTURE_2D, m_flameTex);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, FLAME_WIDTH, FLAME_HEIGHT, 0, GL_RGB,
			GL_UNSIGNED_BYTE, m_cpu.flameBuf.data());
	}

	/* the cube face textures are not made here, the cache makes the texture of a value on
	 * its first use, see faceTextureFor(); the glyphs and the unpack alignment above are
	 * exactly what that first use needs */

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
	gpu_flame_release();

	if (0 != m_flameTex) {
		glDeleteTextures(1, &m_flameTex);
		m_flameTex = 0;
	}
	for (size_t i = 0; i < FACE_CACHE_COUNT; i ++) {
		if (0 != m_faceTex[i]) {
			glDeleteTextures(1, &m_faceTex[i]);
			m_faceTex[i] = 0;
		}
	}

	glBindTexture(GL_TEXTURE_2D, 0);

	m_cubeMesh.clear();
	m_cubeReflectionMesh.clear();
	m_flameQuadMesh.clear();
	m_sphereMesh.clear();
	m_postQuadMesh.clear();
}

/*
 * The cube face texture of a time value, see FACE_CACHE_COUNT. The texture of a value is
 * composed and uploaded on its first use and from then on the cache holds nothing but its id,
 * so a value the scene shows again - which is every value it shows more than once, the seconds
 * cube runs over all of 00..59 every minute - is served by the id alone.
 *
 * Called from Render(), so with the GL context of Kodi current and after prepare_gl() made the
 * glyphs and set the unpack alignment the upload needs. Returns 0 when the cache can not serve
 * the value, which the clock never asks for: it shows 00..59 and the cache holds all of them.
 */
GLuint
CScreensaver3dclock::faceTextureFor(uint32_t value) {

	if (value >= FACE_CACHE_COUNT)
		return (0);

	if (0 != m_faceTex[value])
		return (m_faceTex[value]);	/* an earlier frame made it */

	cpu_face_compose(&m_cpu, value);	/* the one time work of this value */
	glGenTextures(1, &m_faceTex[value]);
	glBindTexture(GL_TEXTURE_2D, m_faceTex[value]);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BITMAP_WIDTH, BITMAP_HEIGHT, 0, GL_RGBA,
		GL_UNSIGNED_BYTE, m_cpu.faceBuf.data());

	kodi::Log(ADDON_LOG_DEBUG, "%s: value %u got its own texture", __func__, value);

	return (m_faceTex[value]);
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

	/* the sampler of the scene shader is the unit 0, see OnEnabled(), so bind on it and not on
	 * whatever unit the host left active: the flame pipeline has its own units now and does not
	 * touch this one, but nothing of the scene should depend on that */
	glActiveTexture(GL_TEXTURE0);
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

	/* the flame shader is only needed when the GPU flame is selected; when it can
	 * not be compiled the field is generated on CPU as usual */
	if (FLAME_GPU == m_flameBackend) {
		if (!m_flameShader.LoadShaderFiles(SHADER_PATH("flame_vert.glsl"), SHADER_PATH("flame_frag.glsl"))
			|| !m_flameShader.CompileAndLink()) {
			kodi::Log(ADDON_LOG_INFO, "%s: failed to load the flame shader, the flame is"
				" generated on CPU", __func__);
			m_flameBackend = FLAME_CPU;
		}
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
	GLuint flameTex;				/* the texture that the flame quad and the reflections use */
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
		if (FLAME_GPU == m_flameBackend) {
			gpu_flame_tick(&state);
		} else {
			cpu_flame_update(&m_cpu);
			glBindTexture(GL_TEXTURE_2D, m_flameTex);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FLAME_WIDTH, FLAME_HEIGHT, GL_RGB,
				GL_UNSIGNED_BYTE, m_cpu.flameBuf.data());
		}
		m_nextFlameMs = cur_time_ms + (uint64_t)(1000 / m_flameFps);
	}

	/* the texture that the scene is drawn with: the colorized field of the GPU flame - the
	 * front pair of it, the colorize of this tick wrote the back one - or the buffer uploaded
	 * by the CPU path above */
	flameTex = (FLAME_GPU == m_flameBackend)
		? m_flameGpu.colorTex[m_flameGpu.colorCur] : m_flameTex;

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
		/* the face texture of the value, see faceTextureFor(): composed and uploaded once
		 * on its first use and only looked up in the cache on every later frame */
		m_cubes[i].digit = time_val[i];
		m_cubes[i].texture = faceTextureFor(time_val[i]);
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
		draw_batch(GL_TRIANGLES, m_flameQuadMesh, modelView, flameTex, true, false);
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
			draw_batch(GL_TRIANGLES, m_cubeReflectionMesh, modelView, flameTex, true, true);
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
// GPU flame

/* the texture units of the flame shader, see CFlameShader and its OnCompiledAndLinked(); the
 * scene and the post process pass sample the unit 0 and so do the shaders of Kodi, which keeps
 * its own textures there, so the pipeline keeps to the units above it: nothing but the pipeline
 * touches them and no pass has to care about what another one left on them */
#define FLAME_UNIT_BASE		4				/* needs 8 texture image units */
#define FLAME_UNIT_FIELD	(FLAME_UNIT_BASE + 0)		/* the texture the previous pass wrote */
#define FLAME_UNIT_SLOT1	(FLAME_UNIT_BASE + 1)		/* the other slot, the resolve only */
#define FLAME_UNIT_BEFORE	(FLAME_UNIT_BASE + 2)		/* the field as the chain starts it */
#define FLAME_UNIT_SEED		(FLAME_UNIT_BASE + 3)		/* the seed column, one byte per block */

/* the columns the chains write and the rows the CPU loops they replicate write */
#define FLAME_CHAIN_LAST	(FLAME_WIDTH - 2)
#define FLAME_FWD_ROWS_LO	1
#define FLAME_BWD_ROWS_LO	2
#define FLAME_ROWS_HI		(FLAME_HEIGHT - 2)

/* the texture of one buffer of the pipeline and its render target, see flame_gpu_ctx_t */
typedef struct flame_buffer_s {
	GLuint *tex;
	GLuint *tgt;
	GLuint filter;	/* the field textures are read texel by texel */
} flame_buffer_t;

/* only the color texture is sampled with the filters of the scene */
#define FLAME_NEAREST	GL_NEAREST
#define FLAME_LINEAR	GL_LINEAR

/*
 * Create the buffers of the pipeline and their render targets, all of them zero filled: the
 * buffers of the CPU version start zeroed too, see cpu_init(). The buffers a tick shares with
 * the CPU or with the scene come in front/back pairs, see flame_gpu_ctx_t. Returns false when
 * some resource can not be created or when the renderer has not enough texture image units for
 * the units of the pipeline, the caller falls back to the CPU flame.
 */
bool
CScreensaver3dclock::gpu_flame_prepare() {
	/* GL 3.0 and OpenGL ES 3.0 do not filter textures with an unsized internal format */
#if defined(HAS_GL) || (defined(HAS_GLES) && HAS_GLES >= 3)
	const GLuint internalFormat = GL_RGBA8;
#else
	const GLuint internalFormat = GL_RGBA;
#endif
	const flame_buffer_t buf[9] = {
		{ &m_flameGpu.stateTex[0], &m_flameGpu.stateFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.stateTex[1], &m_flameGpu.stateFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.fwdTex[0], &m_flameGpu.fwdFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.fwdTex[1], &m_flameGpu.fwdFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.bwdInTex, &m_flameGpu.bwdInFbo, FLAME_NEAREST },
		{ &m_flameGpu.bwdTex[0], &m_flameGpu.bwdFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.bwdTex[1], &m_flameGpu.bwdFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.colorTex[0], &m_flameGpu.colorFbo[0], FLAME_LINEAR },
		{ &m_flameGpu.colorTex[1], &m_flameGpu.colorFbo[1], FLAME_LINEAR }
	};
	/* the seed is only ever sampled, the CPU feeds it, so its pairs have no render targets */
	GLuint *const seed[2] = { &m_flameGpu.seedTex[0], &m_flameGpu.seedTex[1] };
	const std::vector<uint8_t> zeros((size_t)FLAME_WIDTH * FLAME_HEIGHT * 4, 0x00);
	const std::vector<uint8_t> seedZeros((FLAME_WIDTH / 8) * 4, 0x00);
	GLint prevFramebuffer = 0;
	GLint maxUnits = 0;

	glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxUnits);
	if (maxUnits < FLAME_UNIT_BASE + (GLint)4) {
		kodi::Log(ADDON_LOG_INFO, "%s: %d texture image units, the pipeline wants %d of them,"
			" the flame is generated on CPU", __func__, maxUnits, FLAME_UNIT_BASE + 4);
		return (false);
	}

	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFramebuffer);
	m_flameGpu.seedBuf.assign((FLAME_WIDTH / 8) * 4, 0x00);
	m_flameGpu.stateCur = 0;	/* the pairs are new and every one of them is empty, so which */
	m_flameGpu.seedCur = 0;	/* of them is the front one and which is the back one is free */
	m_flameGpu.colorCur = 0;	/* to pick, and the swaps of a tick pick it from now on */

	for (size_t i = 0; i < nitems(buf); i ++) {
		glGenTextures(1, buf[i].tex);
		glBindTexture(GL_TEXTURE_2D, *buf[i].tex);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLfloat)buf[i].filter);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLfloat)buf[i].filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, FLAME_WIDTH, FLAME_HEIGHT, 0,
			GL_RGBA, GL_UNSIGNED_BYTE, zeros.data());
	}

	for (size_t i = 0; i < nitems(seed); i ++) {
		glGenTextures(1, seed[i]);
		glBindTexture(GL_TEXTURE_2D, *seed[i]);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, FLAME_WIDTH / 8, 1, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, seedZeros.data());
	}

	for (size_t i = 0; i < nitems(buf); i ++) {
		glGenFramebuffers(1, buf[i].tgt);
		glBindFramebuffer(GL_FRAMEBUFFER, *buf[i].tgt);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
			*buf[i].tex, 0);
		if (GL_FRAMEBUFFER_COMPLETE != glCheckFramebufferStatus(GL_FRAMEBUFFER)) {
			kodi::Log(ADDON_LOG_INFO, "%s: the render target of the GPU flame is not complete",
				__func__);
			glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFramebuffer);
			return (false);
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFramebuffer);
	glBindTexture(GL_TEXTURE_2D, 0);

	kodi::Log(ADDON_LOG_DEBUG, "%s: the GPU flame resources are ready", __func__);

	return (true);
}

void
CScreensaver3dclock::gpu_flame_release(void) {
	const flame_buffer_t buf[9] = {
		{ &m_flameGpu.stateTex[0], &m_flameGpu.stateFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.stateTex[1], &m_flameGpu.stateFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.fwdTex[0], &m_flameGpu.fwdFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.fwdTex[1], &m_flameGpu.fwdFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.bwdInTex, &m_flameGpu.bwdInFbo, FLAME_NEAREST },
		{ &m_flameGpu.bwdTex[0], &m_flameGpu.bwdFbo[0], FLAME_NEAREST },
		{ &m_flameGpu.bwdTex[1], &m_flameGpu.bwdFbo[1], FLAME_NEAREST },
		{ &m_flameGpu.colorTex[0], &m_flameGpu.colorFbo[0], FLAME_LINEAR },
		{ &m_flameGpu.colorTex[1], &m_flameGpu.colorFbo[1], FLAME_LINEAR }
	};
	GLuint *const seed[2] = { &m_flameGpu.seedTex[0], &m_flameGpu.seedTex[1] };

	for (size_t i = 0; i < nitems(buf); i ++) {
		if (0 != *buf[i].tgt) {
			glBindFramebuffer(GL_FRAMEBUFFER, *buf[i].tgt);
			glDeleteFramebuffers(1, buf[i].tgt);
			*buf[i].tgt = 0;
		}
	}
	glBindFramebuffer(GL_FRAMEBUFFER, 0);

	glBindTexture(GL_TEXTURE_2D, 0);
	for (size_t i = 0; i < nitems(buf); i ++) {
		if (0 != *buf[i].tex) {
			glDeleteTextures(1, buf[i].tex);
			*buf[i].tex = 0;
		}
	}
	for (size_t i = 0; i < nitems(seed); i ++) {
		if (0 != *seed[i]) {
			glDeleteTextures(1, seed[i]);
			*seed[i] = 0;
		}
	}

	m_flameGpu.seedBuf.clear();
}

/*
 * The state a tick of the GPU flame needs: the quad vertex buffer of the post process pass,
 * the viewport of the field, the scissor test which clips every chain pass to the column it
 * writes, the texture units the shader samples, its attributes and the program itself.
 * Saved and applied once per tick by gpu_flame_setup(), gpu_flame_teardown() puts them back,
 * the passes themselves only move the render target, the column and the scissor box. The
 * units of the pipeline are its own ones, so the save/restore covers all of them and the only
 * binding the setup makes itself is the one the upload of the seed bytes needs. False when the
 * state could not be applied: the program is asked for before anything of it is moved, so a
 * setup which returns false has touched nothing and the tick has to be skipped.
 */
bool
CScreensaver3dclock::gpu_flame_setup(void) {

	if (!m_flameShader.ShaderOK() || 0 == m_postVbo)
		return (false);

	glGetIntegerv(GL_VIEWPORT, &m_flameGpu.savedViewport[0]);
	glGetIntegerv(GL_SCISSOR_BOX, &m_flameGpu.savedScissor[0]);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &m_flameGpu.savedActiveTexture);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_flameGpu.savedBuffer);
	m_flameGpu.savedScissorTest = (glIsEnabled(GL_SCISSOR_TEST) != GL_FALSE);
	m_flameGpu.savedCullFace = (glIsEnabled(GL_CULL_FACE) != GL_FALSE);
	for (size_t i = 0; i < nitems(m_flameGpu.savedTexBinding); i ++) {
		glActiveTexture((GLenum)(GL_TEXTURE0 + i));
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_flameGpu.savedTexBinding[i]);
	}

	if (!m_flameShader.EnableShader())
		return (false);

	/* the caches of the last values sent to GL are void now and only the seed unit is bound
	 * right away: the seed texture of this tick lives on it for the whole tick
	 * (gpu_flame_tick() fills it with the bytes the CPU part generates and no pass rebinds
	 * that unit), and the default texture can not take its place - on most drivers it is not a
	 * texture object at all, so it can be neither the target of the upload of the seed bytes
	 * nor the texture the shader samples for the seed column. The saved bindings are the
	 * baseline of the cache of gpu_flame_draw(), they are what the units hold now */
	m_flameGpu.lastFbo = 0xffffffffu;
	for (size_t i = 0; i < nitems(m_flameGpu.lastTex); i ++)
		m_flameGpu.lastTex[i] = (GLuint)m_flameGpu.savedTexBinding[i];
	glActiveTexture((GLenum)(GL_TEXTURE0 + FLAME_UNIT_SEED));
	glBindTexture(GL_TEXTURE_2D, m_flameGpu.seedTex[m_flameGpu.seedCur]);
	m_flameGpu.lastTex[FLAME_UNIT_SEED] = m_flameGpu.seedTex[m_flameGpu.seedCur];
	m_flameGpu.lastMode = -2;
	m_flameGpu.lastColumn = -2;
	m_flameGpu.lastWindow[0] = -2;
	m_flameGpu.lastWindow[1] = -2;
	m_flameGpu.lastLag[0] = -2;
	m_flameGpu.lastLag[1] = -2;
	m_flameGpu.lastLag[2] = -2;

	/* the field fills the whole viewport of the passes and nothing is blended into it,
	 * the passes write every pixel of their target */
	glViewport(0, 0, (GLsizei)FLAME_WIDTH, (GLsizei)FLAME_HEIGHT);
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, 0, (GLsizei)FLAME_WIDTH, (GLsizei)FLAME_HEIGHT);
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);

	glBindBuffer(GL_ARRAY_BUFFER, m_postVbo);

	if (m_flameShader.aPosition >= 0) {
		glEnableVertexAttribArray(m_flameShader.aPosition);
		glVertexAttribPointer(m_flameShader.aPosition, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
			BUFFER_OFFSET(offsetof(vertex_t, pos)));
	}
	if (m_flameShader.aTexcoord >= 0) {
		glEnableVertexAttribArray(m_flameShader.aTexcoord);
		glVertexAttribPointer(m_flameShader.aTexcoord, 2, GL_FLOAT, GL_FALSE, sizeof(vertex_t),
			BUFFER_OFFSET(offsetof(vertex_t, tex)));
	}

	glUniform1i(m_flameShader.uField, FLAME_UNIT_FIELD);
	glUniform1i(m_flameShader.uSlot1, FLAME_UNIT_SLOT1);
	glUniform1i(m_flameShader.uBefore, FLAME_UNIT_BEFORE);
	glUniform1i(m_flameShader.uSeed, FLAME_UNIT_SEED);

	return (true);
}

void
CScreensaver3dclock::gpu_flame_teardown(void) {

	if (!m_flameShader.ShaderOK())
		return;

	if (m_flameShader.aTexcoord >= 0)
		glDisableVertexAttribArray(m_flameShader.aTexcoord);
	if (m_flameShader.aPosition >= 0)
		glDisableVertexAttribArray(m_flameShader.aPosition);

	m_flameShader.DisableShader();

	glBindBuffer(GL_ARRAY_BUFFER, (GLuint)m_flameGpu.savedBuffer);

	for (size_t i = 0; i < nitems(m_flameGpu.savedTexBinding); i ++) {
		glActiveTexture((GLenum)(GL_TEXTURE0 + i));
		glBindTexture(GL_TEXTURE_2D, (GLuint)m_flameGpu.savedTexBinding[i]);
	}
	glActiveTexture((GLenum)(GL_TEXTURE0 + m_flameGpu.savedActiveTexture));

	if (m_flameGpu.savedCullFace)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);

	if (m_flameGpu.savedScissorTest)
		glEnable(GL_SCISSOR_TEST);
	else
		glDisable(GL_SCISSOR_TEST);
	glScissor(m_flameGpu.savedScissor[0], m_flameGpu.savedScissor[1],
		m_flameGpu.savedScissor[2], m_flameGpu.savedScissor[3]);

	glViewport(m_flameGpu.savedViewport[0], m_flameGpu.savedViewport[1],
		m_flameGpu.savedViewport[2], m_flameGpu.savedViewport[3]);
}

/*
 * One pass of the pipeline: the quad of the post process pass drawn into the render target
 * of the buffer it writes, clipped to the column the pass writes (the shader has the same
 * gate in it, so a driver where the scissor test does not apply to a render target only
 * loses the optimization, not the result). The mode, the window, the lags and the samplers
 * are only sent to GL when they changed, a chain sets them once for all of its passes.
 */
void
CScreensaver3dclock::gpu_flame_draw(uint32_t mode, GLuint dstFbo, GLuint tex0, GLuint tex1, GLuint tex2,
    int column, int winLo, int winHi, int lagLo, int lagMid, int lagHi) {

	if (0 == dstFbo)
		return;

	if (dstFbo != m_flameGpu.lastFbo) {
		glBindFramebuffer(GL_FRAMEBUFFER, dstFbo);
		m_flameGpu.lastFbo = dstFbo;
	}
	if ((int)mode != m_flameGpu.lastMode) {
		glUniform1i(m_flameShader.uMode, (GLint)mode);
		m_flameGpu.lastMode = (int)mode;
	}
	if (winLo != m_flameGpu.lastWindow[0] || winHi != m_flameGpu.lastWindow[1]) {
		glUniform2f(m_flameShader.uWindow, (GLfloat)winLo, (GLfloat)winHi);
		m_flameGpu.lastWindow[0] = winLo;
		m_flameGpu.lastWindow[1] = winHi;
	}
	if (lagLo != m_flameGpu.lastLag[0]) {
		glUniform1i(m_flameShader.uLagLo, lagLo);
		m_flameGpu.lastLag[0] = lagLo;
	}
	if (lagMid != m_flameGpu.lastLag[1]) {
		glUniform1i(m_flameShader.uLagMid, lagMid);
		m_flameGpu.lastLag[1] = lagMid;
	}
	if (lagHi != m_flameGpu.lastLag[2]) {
		glUniform1i(m_flameShader.uLagHi, lagHi);
		m_flameGpu.lastLag[2] = lagHi;
	}
	if (column != m_flameGpu.lastColumn) {
		glUniform1i(m_flameShader.uColumn, column);
		m_flameGpu.lastColumn = column;
	}
	if (tex0 != m_flameGpu.lastTex[FLAME_UNIT_FIELD]) {
		glActiveTexture((GLenum)(GL_TEXTURE0 + FLAME_UNIT_FIELD));
		glBindTexture(GL_TEXTURE_2D, tex0);
		m_flameGpu.lastTex[FLAME_UNIT_FIELD] = tex0;
	}
	if (tex1 != m_flameGpu.lastTex[FLAME_UNIT_SLOT1]) {
		glActiveTexture((GLenum)(GL_TEXTURE0 + FLAME_UNIT_SLOT1));
		glBindTexture(GL_TEXTURE_2D, tex1);
		m_flameGpu.lastTex[FLAME_UNIT_SLOT1] = tex1;
	}
	if (tex2 != m_flameGpu.lastTex[FLAME_UNIT_BEFORE]) {
		glActiveTexture((GLenum)(GL_TEXTURE0 + FLAME_UNIT_BEFORE));
		glBindTexture(GL_TEXTURE_2D, tex2);
		m_flameGpu.lastTex[FLAME_UNIT_BEFORE] = tex2;
	}

	/* the chain passes are clipped to their column, the fullscreen ones cover the field */
	if (column >= 0)
		glScissor(column, winLo, 1, winHi - winLo + 1);
	else
		glScissor(0, 0, (GLsizei)FLAME_WIDTH, (GLsizei)FLAME_HEIGHT);

	glDrawArrays(GL_TRIANGLES, 0, 6);
}

/*
 * One tick of the GPU flame, the pipeline of flame_frag.glsl, verified against
 * cpu_flame_update() by gs10.c and gsrt.c of tools/: the CPU part fills the same
 * random bytes as the seed loop of the CPU version uses, one per 8 pixels block of the seed
 * column, the two chains then run one column per pass so that the field evolves in exactly
 * the in place order of the CPU loops, the resolve of the forward chain assembles the
 * texture the backward chain reads for the taps its order leaves at the value the forward
 * chain gave them, its own resolve gives the field of the next tick and the colorize the
 * texture the scene samples. 2047 draws per tick, 3 of them fullscreen.
 *
 * The swaps at the top are the double buffering of the buffers the tick shares with the CPU
 * and with the scene, see flame_gpu_ctx_t: the CPU uploads its bytes into the pair the
 * previous tick did not touch and the swap makes it the pair this tick samples, the colorize
 * writes the pair the scene showed last tick and the scene samples the pair the previous tick
 * colorized. The chains, the resolves and the buffers they read keep to what the verification
 * pinned, the buffers only change sides between the ticks and the data of a tick is the data
 * of the same tick.
 */
void
CScreensaver3dclock::gpu_flame_tick(const gl_state_t *state) {
	uint32_t k;

	if (!m_flameShader.ShaderOK() || 0 == m_postVbo || 0 == m_flameGpu.stateFbo[0])
		return;

	for (size_t i = 0; i < m_flameGpu.seedBuf.size(); i += 4)
		m_flameGpu.seedBuf[i] = cpu_rand_byte(&m_cpu);

	/* the pairs change sides before anything is read or written: what the tick writes is what
	 * the CPU and the scene used last tick, what they use now is what last tick produced */
	m_flameGpu.seedCur ^= 1;
	m_flameGpu.colorCur ^= 1;

	if (!gpu_flame_setup())
		return;

	/* the seed texture is on its unit, which is the active one: gpu_flame_setup() binds
	 * both, bound again here so that the upload can not land on another texture */
	glActiveTexture((GLenum)(GL_TEXTURE0 + FLAME_UNIT_SEED));
	glBindTexture(GL_TEXTURE_2D, m_flameGpu.seedTex[m_flameGpu.seedCur]);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FLAME_WIDTH / 8, 1, GL_RGBA, GL_UNSIGNED_BYTE,
		m_flameGpu.seedBuf.data());

	/* the forward chain, what it reads for the taps of its first column is the state at
	 * the start of the tick, that is the pair the previous tick resolved; the y + 1 tap of
	 * its stencil is the one the CPU order leaves at last tick's value */
	for (k = 1; k <= FLAME_CHAIN_LAST; k ++) {
		const uint32_t dst = k & 1;
		const uint32_t src = (1 == k) ? 0xffffffffu : (k - 1) & 1;
		gpu_flame_draw(FLAME_MODE_CHAIN, m_flameGpu.fwdFbo[dst],
			(0xffffffffu == src) ? m_flameGpu.stateTex[m_flameGpu.stateCur] : m_flameGpu.fwdTex[src],
			m_flameGpu.stateTex[m_flameGpu.stateCur], m_flameGpu.stateTex[m_flameGpu.stateCur],
			(int)k, FLAME_FWD_ROWS_LO, FLAME_ROWS_HI, 0, 0, 1);
	}
	gpu_flame_draw(FLAME_MODE_RESOLVE, m_flameGpu.bwdInFbo, m_flameGpu.fwdTex[0],
		m_flameGpu.fwdTex[1], m_flameGpu.stateTex[m_flameGpu.stateCur], -1, FLAME_FWD_ROWS_LO,
		FLAME_ROWS_HI, 0, 0, 0);

	/* the backward chain, the mirror image: it is the y - 1 tap which is not its own */
	for (k = 1; k <= FLAME_CHAIN_LAST; k ++) {
		const uint32_t dst = k & 1;
		const uint32_t src = (1 == k) ? 0xffffffffu : (k - 1) & 1;
		gpu_flame_draw(FLAME_MODE_CHAIN, m_flameGpu.bwdFbo[dst],
			(0xffffffffu == src) ? m_flameGpu.bwdInTex : m_flameGpu.bwdTex[src],
			m_flameGpu.bwdInTex, m_flameGpu.bwdInTex, (int)k, FLAME_BWD_ROWS_LO, FLAME_ROWS_HI,
			1, 0, 0);
	}
	/* the resolve writes the back pair of the state and the swap below gives it to the next
	 * tick, so the tick never writes the pair it ran on */
	gpu_flame_draw(FLAME_MODE_RESOLVE, m_flameGpu.stateFbo[m_flameGpu.stateCur ^ 1],
		m_flameGpu.bwdTex[0], m_flameGpu.bwdTex[1], m_flameGpu.bwdInTex, -1,
		FLAME_BWD_ROWS_LO, FLAME_ROWS_HI, 0, 0, 0);
	m_flameGpu.stateCur ^= 1;

	/* the colorize colorizes what the resolve of this tick wrote and writes the back pair of
	 * the color, the front one is what the scene is sampling right now */
	gpu_flame_draw(FLAME_MODE_COLORIZE, m_flameGpu.colorFbo[m_flameGpu.colorCur ^ 1],
		m_flameGpu.stateTex[m_flameGpu.stateCur], m_flameGpu.stateTex[m_flameGpu.stateCur],
		m_flameGpu.stateTex[m_flameGpu.stateCur], -1, FLAME_BWD_ROWS_LO, FLAME_ROWS_HI,
		0, 0, 0);

	gpu_flame_teardown();

	/* the tick is a detour into the flame textures, back to the framebuffer of Kodi and to
	 * the blend and depth state it was drawn with */
	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)state->framebufferBinding);

	if (state->blend)
		glEnable(GL_BLEND);
	else
		glDisable(GL_BLEND);

	if (state->depthTest)
		glEnable(GL_DEPTH_TEST);
	else
		glDisable(GL_DEPTH_TEST);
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

void
CFlameShader::OnCompiledAndLinked() {

	uField = glGetUniformLocation(ProgramHandle(), "u_field");
	uSlot1 = glGetUniformLocation(ProgramHandle(), "u_slot1");
	uBefore = glGetUniformLocation(ProgramHandle(), "u_before");
	uSeed = glGetUniformLocation(ProgramHandle(), "u_seed");
	uMode = glGetUniformLocation(ProgramHandle(), "u_mode");
	uColumn = glGetUniformLocation(ProgramHandle(), "u_column");
	uWindow = glGetUniformLocation(ProgramHandle(), "u_window");
	uLagLo = glGetUniformLocation(ProgramHandle(), "u_lag_lo");
	uLagMid = glGetUniformLocation(ProgramHandle(), "u_lag_mid");
	uLagHi = glGetUniformLocation(ProgramHandle(), "u_lag_hi");
	aPosition = glGetAttribLocation(ProgramHandle(), "a_position");
	aTexcoord = glGetAttribLocation(ProgramHandle(), "a_texcoord");
}

ADDONCREATOR(CScreensaver3dclock);
