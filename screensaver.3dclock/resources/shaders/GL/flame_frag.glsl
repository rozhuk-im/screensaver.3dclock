#version 150

// varying
in vec2 v_texcoord;

// uniform
uniform sampler2D u_field;   /* the texture written by the previous pass of the chain */
uniform sampler2D u_slot1;   /* the second slot of the ping-pong, used by the resolve */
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

out vec4 fragColor;

/*
 * One column of the flame field per pass: the add-on runs 1022 chained passes per chain
 * and each pass computes the column it is told to write (u_column, the quad is clipped
 * to it) from the column the previous pass wrote, so the field evolves in exactly the
 * order cpu_flame_update() does and is bitwise identical to it for the same seed bytes.
 *
 * THE MAPPING (the one the add-on uses for real: the CPU buffer is a linear array,
 * index = row * 1024 + col, uploaded row major, so index n becomes the pixel
 * (x = n % 1024, y = n / 1024), i.e. the CPU element [i][j] is the pixel (x = j, y = i)).
 * cpu_flame_update() of src/cpu.cpp written in this space is:
 *   seed loop : the pixel COLUMN x = 0, one seed byte per 8 pixels, all rows
 *   forward   : for y = 1..1022, for x = 1..1022, in place:
 *               p(x,y) = f(p(x-1,y-1), p(x-1,y), p(x-1,y+1))
 *   backward  : for y = 1022..2, for x = 1..1022, in place, the same stencil; the
 *               recomputed value is written back and colorized: x 1..1022, y 2..1022
 *   the rows 0 and 1023 and the column 1023 are never written, they keep last tick's values
 *
 * WHICH TEXTURE A TAP MUST READ. A pass can only read what an earlier pass wrote, and the
 * in place order of the CPU decides what is already there when a tap is read:
 *   forward  : when the CPU computes (x,y), the taps (x-1,y-1) and (x-1,y) hold this
 *              tick's values (row y-1 was finished by the previous turn of its outer
 *              loop, column x-1 of row y by the previous turn of its inner one) while the
 *              tap (x-1,y+1) still holds LAST tick's value -> u_lag_hi = 1;
 *   backward : the mirror image, (x-1,y) and (x-1,y+1) hold backward values and the tap
 *              (x-1,y-1) holds the forward one -> u_lag_lo = 1.
 * A tap landing on a row the chain does not write (its boundary rows) reads u_before too,
 * and any tap landing on the column x = 0 reads the seed texture, because the CPU wrote
 * that column before it ran its loops. u_before is the texture that held the field before
 * this chain: the tick start for the forward chain, the resolved forward result for the
 * backward one.
 *
 * The resolve assembles the field the strip passes scattered over the two slots: every
 * column belongs to the slot whose parity matches it, what no pass wrote comes from
 * u_before and the seed column from the seed texture. The colorize is the palette step of
 * the backward loop of the CPU. Verified pixel by pixel against cpu_flame_update() twice,
 * in tools/_scratch/gs10.c, the CPU model of this pipeline with explicit index arithmetic
 * everywhere and a sensitivity table saying that every knob of it must move the result, and
 * in tools/_scratch/gsrt.c, which compiles these files from disk and runs them through the
 * pipeline on a real context: bitwise identical to cpu.cpp at every stage at 3, 20 and 100
 * ticks, both with the scissor and drawing unclipped on the gate. The GLES twin is identical
 * too, and it needs the rounding of the lookups to the whole byte for it, see its header.
 */
float field_at(ivec2 p)
{
  return floor(texelFetch(u_field, p, 0).r * 255.0 + 0.5);
}

float slot1_at(ivec2 p)
{
  return floor(texelFetch(u_slot1, p, 0).r * 255.0 + 0.5);
}

float before_at(ivec2 p)
{
  return floor(texelFetch(u_before, p, 0).r * 255.0 + 0.5);
}

float seed_at(int b)
{
  return floor(texelFetch(u_seed, ivec2(b, 0), 0).r * 255.0 + 0.5);
}

/* the value of one tap of the stencil, lag = 1 when it must come from u_before */
float tap_at(ivec2 p, int lag)
{
  if (0 == p.x)
    return seed_at(p.y / 8);
  if (1 == lag || p.y < int(u_window.x) || p.y > int(u_window.y))
    return before_at(p);
  return field_at(p);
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

/* the (uint8_t)(sum / 2.97f) and the tmp > 1 test of the CPU code. The division is done
 * in integers here, as sum * 100 / 297, which is its exact form: it gives the value the
 * CPU code gives for every sum of three bytes (checked over all of them), so the result
 * does not depend any more on how a front end spells a float division - that division was
 * the one thing here a front end could compute differently, see the note above. The
 * lookups hand whole bytes to it, which is what makes sum * 100.0 exact. */
float step_field(float sum)
{
  int v = int(sum * 100.0 + 0.5) / 297;
  if (v >= 256) /* the cast of the CPU version wraps, 3 * 255 gives 257 -> 1 */
    v -= 256;
  if (v > 1)
    v -= 1;
  else
    v = 0;
  return float(v);
}

void main()
{
  ivec2 p = ivec2(gl_FragCoord.xy);

  if (FLAME_MODE_COLORIZE == u_mode)
  {
    /* the CPU colorizes only rows 2..1022 and columns 1..1022 of the buffer, the
     * rest of it is never touched by its colorize loop and stays black */
    if (p.x >= 1 && p.x <= 1022 && p.y >= 2 && p.y <= 1022)
      fragColor = vec4(palette(field_at(p)), 1.0);
    else
      fragColor = vec4(0.0, 0.0, 0.0, 1.0);

    return;
  }

  if (FLAME_MODE_RESOLVE == u_mode)
  {
    float v;
    if (p.x >= 1 && p.x <= 1022 && p.y >= int(u_window.x) && p.y <= int(u_window.y))
      v = (0 == p.x - 2 * (p.x / 2)) ? field_at(p) : slot1_at(p); /* the slot the pass wrote it into, the
         same parity test as the GLES shader (no modulo there) */
    else if (0 == p.x)
      v = seed_at(p.y / 8);
    else
      v = before_at(p);
    fragColor = vec4(v / 255.0, 0.0, 0.0, 1.0);
    return;
  }

  /* FLAME_MODE_CHAIN: the quad is clipped to this column, the gate is kept so that the
   * pass stays right when it is drawn unclipped */
  if (u_column >= 0 && p.x != u_column)
    discard;
  if (p.y < int(u_window.x) || p.y > int(u_window.y))
    discard;

  fragColor = vec4(step_field(tap_at(p + ivec2(-1, -1), u_lag_lo)
    + tap_at(p + ivec2(-1, 0), u_lag_mid)
    + tap_at(p + ivec2(-1, 1), u_lag_hi)) / 255.0, 0.0, 0.0, 1.0);
}
