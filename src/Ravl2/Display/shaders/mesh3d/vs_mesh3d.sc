// The 3D view's vertices: positions to clip space, normals to view space for lighting.
$input a_position, a_normal, a_color0
$output v_normal, v_color0

#include <bgfx_shader.sh>

void main()
{
  gl_Position = mul(u_modelViewProj, vec4(a_position, 1.0));
  v_normal = mul(u_modelView, vec4(a_normal, 0.0)).xyz;
  v_color0 = a_color0;
  // Points: bgfx's shader language can't set a size for SPIR-V or Metal, so they're as the driver draws them
  // (one pixel; bgfx silences Vulkan's warning that none was written).
}
