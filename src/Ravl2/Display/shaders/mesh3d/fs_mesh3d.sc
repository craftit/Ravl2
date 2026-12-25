// Lit by a light at the camera, on both sides of a face (meshes can be open or inside out); points and lines
// (u_params.x = 0) are drawn in their own colour.
$input v_normal, v_color0

#include <bgfx_shader.sh>

uniform vec4 u_params;

void main()
{
  float shade = 1.0;
  float len = length(v_normal);
  if(u_params.x > 0.5 && len > 0.0) {
    shade = 0.25 + 0.75 * abs(v_normal.z) / len;
  }
  gl_FragColor = vec4(v_color0.rgb * shade, v_color0.a);
}
