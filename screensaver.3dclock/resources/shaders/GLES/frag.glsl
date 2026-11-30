#version 100

precision mediump float;

// varying
varying vec4 v_color;
varying vec3 v_normal;
varying vec2 v_texcoord;

// uniform
uniform sampler2D u_texture;
uniform bool u_texturing;
uniform bool u_lighting;
uniform vec3 u_lightDirection;
uniform vec3 u_lightAmbient;
uniform vec3 u_lightDiffuse;
uniform vec3 u_globalAmbient;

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
}
