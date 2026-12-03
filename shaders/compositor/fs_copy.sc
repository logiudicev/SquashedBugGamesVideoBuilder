$input v_texcoord0

// Draws a linear, premultiplied picture (an intermediate target) as it is,
// scaled by a brightness and an opacity.

#include <bgfx_shader.sh>

SAMPLER2D(s_tex, 0);

uniform vec4 u_imageParams; // x: opacity, y: brightness

void main()
{
	vec4 texel = texture2D(s_tex, v_texcoord0);
	gl_FragColor = vec4(texel.rgb * u_imageParams.y, texel.a) * u_imageParams.x;
}
