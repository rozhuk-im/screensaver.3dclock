#version 100

// attribute
attribute vec3 a_position;
attribute vec3 a_normal;
attribute vec4 a_color;
attribute vec2 a_texcoord;

// uniform
uniform mat4 u_projectionMatrix;
uniform mat4 u_modelViewMatrix;
uniform mat3 u_normalMatrix;

// varying
varying vec4 v_color;
varying vec3 v_normal;
varying vec2 v_texcoord;

void main()
{
  gl_Position = u_projectionMatrix * u_modelViewMatrix * vec4(a_position, 1.0);
  v_normal = u_normalMatrix * a_normal;
  v_color = a_color;
  v_texcoord = a_texcoord;
}
