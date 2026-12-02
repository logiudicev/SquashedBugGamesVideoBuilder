$input v_texcoord0

// Converts the finished linear picture to display encoding for the encoder,
// with dither so that reducing 16-bit float to 8 bits cannot band.

#include <bgfx_shader.sh>
#include "common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_outputParams; // x: dither amount in 8-bit steps (0 disables), y: per-frame seed

float hash(vec2 p)
{
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

void main()
{
	vec4 texel = texture2D(s_tex, v_texcoord0);
	vec3 colour = toDisplay(texel.rgb);
	// Triangular noise of plus or minus one step, the standard choice: it
	// removes banding without adding visible grain or shifting the average.
	vec2 p = gl_FragCoord.xy + u_outputParams.y * vec2(17.0, 59.0);
	float noise = hash(p) + hash(p + vec2(113.5, 271.9)) - 1.0;
	colour += noise * u_outputParams.x / 255.0;
	gl_FragColor = vec4(clamp(colour, 0.0, 1.0), 1.0);
}
