// The 3D view's vertices: positions to clip space, normals to view space for lighting.
// Points bigger than a pixel (u_params.y, their size in pixels, above 0) come as squares of four vertices, each
// with its corner (-1 or 1, -1 or 1) in a_normal.xy: the corner is moved out from the point's centre by half
// the size, in pixels whatever the depth (u_params.zw: 1 / the view's width and height).
$input a_position, a_normal, a_color0
$output v_normal, v_color0

#include <bgfx_shader.sh>

uniform vec4 u_params;

void main()
{
  vec4 clip = mul(u_modelViewProj, vec4(a_position, 1.0));
  if(u_params.y > 0.0) {
    clip.xy += a_normal.xy * u_params.y * u_params.zw * clip.w;
    v_normal = vec3(0.0, 0.0, 0.0);
  } else {
    v_normal = mul(u_modelView, vec4(a_normal, 0.0)).xyz;
  }
  gl_Position = clip;
  v_color0 = a_color0;
  // Single-pixel points: bgfx's shader language can't set a size for SPIR-V or Metal, so they're as the driver
  // draws them (one pixel; bgfx silences Vulkan's warning that none was written).
}
