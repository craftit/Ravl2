// Textured meshes are drawn unlit, in their image's own colours, so a reconstruction can be checked against what
// the camera saw.
$input v_texcoord0

#include <bgfx_shader.sh>

SAMPLER2D(s_texColour, 0);

void main()
{
  gl_FragColor = vec4(texture2D(s_texColour, v_texcoord0).rgb, 1.0);
}
