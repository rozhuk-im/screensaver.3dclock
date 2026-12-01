#version 100

#ifdef GL_OES_standard_derivatives
#extension GL_OES_standard_derivatives : enable
#endif

precision mediump float;

// varying
varying vec4 v_color;
varying vec3 v_normal;
varying vec2 v_texcoord;
varying vec3 v_bary;

// uniform
uniform sampler2D u_texture;
uniform bool u_texturing;
uniform bool u_lighting;
uniform bool u_edge_aa;
uniform vec3 u_lightDirection;
uniform vec3 u_lightAmbient;
uniform vec3 u_lightDiffuse;
uniform vec3 u_globalAmbient;

/*
 * Analytic edge antialiasing, see vertex_set_bary() of src/cpu.cpp: every quad is
 * two triangles, the two vertices of the quad diagonal use the slots 0 and 1 of the
 * barycentric attribute and the apex of each triangle uses the slot 2, so the minimum
 * over the first two components is the distance to the border of the quad and the
 * diagonal of the quad stays invisible. Dividing it by the change of that distance
 * over one pixel gives the coverage of the pixel.
 *
 * Only the alpha channel is dimmed, this is exactly what the SRC_ALPHA / ONE blending
 * of the original program needs for a smooth edge. The spheres are drawn without
 * blending, so for them this has no effect.
 *
 * fwidth() needs GL_OES_standard_derivatives on OpenGL ES, without it the attribute
 * is not used at all and the shaders stay as they were.
 */
float
edge_coverage(vec3 bary)
{
#ifdef GL_OES_standard_derivatives
  float d = min(bary.x, bary.y);
  float w = fwidth(d);

  if (w <= 0.0)
    return 1.0;

  return clamp(d / w, 0.0, 1.0);
#else
  return 1.0;
#endif
}

void main()
{
  vec4 texel = vec4(1.0, 1.0, 1.0, 1.0);
  vec4 color = v_color;
  vec3 n;
  float ndl;

  if (u_texturing)
    texel = texture2D(u_texture, v_texcoord);

  if (u_lighting)
  {
    /* GL_LIGHT_MODEL_TWO_SIDE is GL_FALSE in the original program, so the normal
     * is not reversed for back facing polygons */
    n = normalize(v_normal);
    ndl = max(0.0, dot(n, normalize(u_lightDirection)));
    color.rgb = v_color.rgb * (u_globalAmbient + u_lightAmbient + u_lightDiffuse * ndl);
  }

  color = clamp(color, 0.0, 1.0);

  /* GL_MODULATE of the original code */
  gl_FragColor = color * texel;

  if (u_edge_aa)
    gl_FragColor.a *= edge_coverage(v_bary);
}
