$input v_texcoord0

// One direction of a Gaussian blur on a linear, premultiplied picture.

#include <bgfx_shader.sh>

SAMPLER2D(s_tex, 0);

uniform vec4 u_blurStep; // xy: one sample step in texture coordinates

void main()
{
	// Nine-tap Gaussian (sigma about 2 texels) in five bilinear fetches.
	vec4 sum = texture2D(s_tex, v_texcoord0) * 0.2270270270;
	sum += texture2D(s_tex, v_texcoord0 + u_blurStep.xy * 1.3846153846) * 0.3162162162;
	sum += texture2D(s_tex, v_texcoord0 - u_blurStep.xy * 1.3846153846) * 0.3162162162;
	sum += texture2D(s_tex, v_texcoord0 + u_blurStep.xy * 3.2307692308) * 0.0702702703;
	sum += texture2D(s_tex, v_texcoord0 - u_blurStep.xy * 3.2307692308) * 0.0702702703;
	gl_FragColor = sum;
}
