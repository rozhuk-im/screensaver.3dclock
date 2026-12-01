#version 100

// the filter offsets of FXAA are one texel wide, mediump is not enough for them on
// big screens
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

// varying
varying vec2 v_texcoord;

// uniform
uniform sampler2D u_texture;
uniform int u_mode;   /* POST_MODE_* of src/Screensaver3dclock.h, keep in sync */
uniform vec2 u_texel; /* 1.0 / size of the render target */

#define POST_MODE_COPY  0
#define POST_MODE_FXAA  1
#define POST_MODE_BOX2X 2

/*
 * FXAA, the classic GLSL port which works from texture reads only, so no derivative
 * functions and no extensions are needed. The alpha channel of the source pixel is
 * always passed through unchanged, Kodi composites the screensaver with it.
 */
#define FXAA_REDUCE_MIN (1.0 / 128.0)
#define FXAA_REDUCE_MUL (1.0 / 8.0)
#define FXAA_SPAN_MAX   8.0

vec4 fxaa(sampler2D tex, vec2 uv, vec2 inv)
{
  const vec3 luma = vec3(0.299, 0.587, 0.114);
  vec4 texColor = texture2D(tex, uv);
  vec3 rgbNW = texture2D(tex, uv + vec2(-1.0, -1.0) * inv).rgb;
  vec3 rgbNE = texture2D(tex, uv + vec2( 1.0, -1.0) * inv).rgb;
  vec3 rgbSW = texture2D(tex, uv + vec2(-1.0,  1.0) * inv).rgb;
  vec3 rgbSE = texture2D(tex, uv + vec2( 1.0,  1.0) * inv).rgb;
  vec3 rgbM = texColor.rgb;
  vec2 dir;
  vec3 rgbA;
  vec3 rgbB;
  float lumaNW = dot(rgbNW, luma);
  float lumaNE = dot(rgbNE, luma);
  float lumaSW = dot(rgbSW, luma);
  float lumaSE = dot(rgbSE, luma);
  float lumaM = dot(rgbM, luma);
  float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
  float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
  float lumaB;
  float dirReduce;
  float rcpDirMin;

  dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
  dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));
  dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * FXAA_REDUCE_MUL), FXAA_REDUCE_MIN);
  rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
  dir = min(vec2(FXAA_SPAN_MAX, FXAA_SPAN_MAX), max(vec2(-FXAA_SPAN_MAX, -FXAA_SPAN_MAX), dir * rcpDirMin)) * inv;

  rgbA = 0.5 * (texture2D(tex, uv + dir * (1.0 / 3.0 - 0.5)).rgb
      + texture2D(tex, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
  rgbB = rgbA * 0.5 + 0.25 * (texture2D(tex, uv + dir * -0.5).rgb
      + texture2D(tex, uv + dir * 0.5).rgb);

  lumaB = dot(rgbB, luma);

  if (lumaB < lumaMin || lumaB > lumaMax)
    return vec4(rgbA, texColor.a);

  return vec4(rgbB, texColor.a);
}

/* average of the 2x2 block of the render target which belongs to this pixel */
vec4 box2x(sampler2D tex, vec2 uv, vec2 inv)
{
  vec2 h = 0.5 * inv;
  vec4 a = texture2D(tex, uv + vec2(-h.x, -h.y));
  vec4 b = texture2D(tex, uv + vec2( h.x, -h.y));
  vec4 c = texture2D(tex, uv + vec2(-h.x,  h.y));
  vec4 d = texture2D(tex, uv + vec2( h.x,  h.y));

  return 0.25 * (a + b + c + d);
}

void main()
{
  if (POST_MODE_FXAA == u_mode)
  {
    gl_FragColor = fxaa(u_texture, v_texcoord, u_texel);
    return;
  }

  if (POST_MODE_BOX2X == u_mode)
  {
    gl_FragColor = box2x(u_texture, v_texcoord, u_texel);
    return;
  }

  gl_FragColor = texture2D(u_texture, v_texcoord);
}
