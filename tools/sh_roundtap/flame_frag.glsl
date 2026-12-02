#version 100

/* the lookups of the field, of the slots and of the seed texture address single texels,
   mediump is not enough for the coordinates on big screens */
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
precision highp int;
#else
precision mediump float;
precision mediump int;
#endif

// varying
varying vec2 v_texcoord;

// uniforms, the sampler indices are fixed by the add-on
uniform sampler2D u_field;   /* the texture written by the previous pass of the chain */
uniform sampler2D u_slot1;   /* the second slot of the ping-pong, for the resolve only */
uniform sampler2D u_before;  /* the state before this chain: the tick start or the forward result */
uniform sampler2D u_seed;    /* 128 x 1 texture, one byte per 8 pixels block of the seed column */
uniform int u_mode;          /* FLAME_MODE_* of src/Screensaver3dclock.h, keep in sync */
uniform int u_column;        /* the column this pass writes, -1 = every column */
uniform vec2 u_window;       /* the rows this chain writes: lo, hi */
uniform int u_lag_lo;        /* 1: the y-1 tap of the stencil reads u_before */
uniform int u_lag_mid;       /* 1: the y tap reads u_before */
uniform int u_lag_hi;        /* 1: the y+1 tap reads u_before */

#define FLAME_MODE_CHAIN    0
#define FLAME_MODE_RESOLVE  1
#define FLAME_MODE_COLORIZE 2

#define FLAME_W             1024.0
#define FLAME_H             1024.0
#define SEED_W              128.0

/*
 * One column of the flame field per pass, the OpenGL ES twin of the GL shader: see the
 * comment there for the buffer to pixel mapping, for the rule saying which texture a tap
 * must read and for the pipeline the add-on runs per tick (1022 chained passes per chain
 * and two chains, the resolves and the colorize). All lookups address single texels
 * through their centers and the add-on samples every input with GL_NEAREST, so the exact
 * integer positions of the CPU version are preserved. The samplers stay out of the parameter
 * lists, GLSL ES 1.00 does not like that everywhere.
 *
 * THE ONE PLACE WHERE IT IS NOT BITWISE IDENTICAL to cpu.cpp is step_field() below. On the
 * Mesa ES front end the division of a sum that is an exact multiple of 297 lands just under
 * the integer, so those pixels come out one field value too low, and they are the only
 * ones: 400 on the first tick and every one of them -1, growing with the field on every
 * tick after. It is not the pipeline, the parity test or the texel addressing, the same
 * shaders with the lookups on texelFetch, with the index taken by plain truncation and with
 * the constant spelled 2.97f give exactly the same 400, forcing mediump moves it to 347 and
 * a double reference gives 390 here against 10 for the GL shader, so neither path computes
 * in double. The numbers are in tools/_scratch/gsrt.c.
 */
float field_at(int x, int y)
{
  return floor(texture2D(u_field, vec2((float(x) + 0.5) / FLAME_W, (float(y) + 0.5) / FLAME_H)).r * 255.0 + 0.5);
}

float slot1_at(int x, int y)
{
  return floor(texture2D(u_slot1, vec2((float(x) + 0.5) / FLAME_W, (float(y) + 0.5) / FLAME_H)).r * 255.0 + 0.5);
}

float before_at(int x, int y)
{
  return floor(texture2D(u_before, vec2((float(x) + 0.5) / FLAME_W, (float(y) + 0.5) / FLAME_H)).r * 255.0 + 0.5);
}

float seed_at(int b)
{
  return floor(texture2D(u_seed, vec2((float(b) + 0.5) / SEED_W, 0.5)).r * 255.0 + 0.5);
}

/* the value of one tap of the stencil, lag = 1 when it must come from u_before */
float tap_at(int x, int y, int lag)
{
  if (0 == x)
    return seed_at(y / 8);
  if (1 == lag || y < int(u_window.x) || y > int(u_window.y))
    return before_at(x, y);
  return field_at(x, y);
}

/* cpu_init() palette: four linear segments of 64 values, 4 units per step */
vec3 palette(float v)
{
  if (v < 64.0)
    return vec3(v * 4.0 / 255.0, 0.0, 0.0);
  if (v < 128.0)
    return vec3(1.0, (v - 64.0) * 4.0 / 255.0, 0.0);
  if (v < 192.0)
    return vec3(1.0, 1.0, (v - 128.0) * 4.0 / 255.0);
  return vec3(1.0, 1.0, 1.0);
}

/* the (uint8_t)(sum / 2.97f) and the tmp > 1 test of the CPU code */
float step_field(float sum)
{
  float v = floor(sum / 2.97); /* float as in the CPU code, double would round
   differently when the sum is a multiple of 297 */
  if (v >= 256.0) /* the cast of the CPU version wraps, 3 * 255 gives 257 -> 1 */
    v -= 256.0;
  if (v > 1.0)
    v -= 1.0;
  else
    v = 0.0;
  return v;
}

void main()
{
  int x = int(gl_FragCoord.x - 0.5);	/* the index of this pixel in the field */
  int y = int(gl_FragCoord.y - 0.5);

  if (FLAME_MODE_COLORIZE == u_mode)
  {
    /* the CPU colorizes only rows 2..1022 and columns 1..1022 of the buffer, the
     * rest of it is never touched by its colorize loop and stays black */
    if (x >= 1 && x <= 1022 && y >= 2 && y <= 1022)
      gl_FragColor = vec4(palette(field_at(x, y)), 1.0);
    else
      gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);

    return;
  }

  if (FLAME_MODE_RESOLVE == u_mode)
  {
    float v;
    if (x >= 1 && x <= 1022 && y >= int(u_window.x) && y <= int(u_window.y))
      v = (0 == x - 2 * (x / 2)) ? field_at(x, y) : slot1_at(x, y); /* the slot the pass wrote it into, the
         modulo operator does not exist in GLSL ES 1.00 so the parity is done with division */
    else if (0 == x)
      v = seed_at(y / 8);
    else
      v = before_at(x, y);
    gl_FragColor = vec4(v / 255.0, 0.0, 0.0, 1.0);
    return;
  }

  /* FLAME_MODE_CHAIN: the driver clips the quad to this column, the gate is kept so
   * that the pass is right even when it is drawn unclipped */
  if (u_column >= 0 && x != u_column)
    discard;
  if (y < int(u_window.x) || y > int(u_window.y))
    discard;

  gl_FragColor = vec4(step_field(tap_at(x - 1, y - 1, u_lag_lo) + tap_at(x - 1, y, u_lag_mid)
    + tap_at(x - 1, y + 1, u_lag_hi)) / 255.0, 0.0, 0.0, 1.0);
}
