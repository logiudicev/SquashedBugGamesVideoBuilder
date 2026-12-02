$input v_texcoord0

// Draws a display-encoded picture with straight alpha into the linear,
// premultiplied working space, with a choice of scaling filter.

#include <bgfx_shader.sh>
#include "common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_imageSize;   // xy: texture size in pixels, zw: 1 / size
uniform vec4 u_imageParams; // x: opacity, y: brightness, z: filter (0 smooth, 1 pixel-sharp), w: unused

// Catmull-Rom filtering in nine bilinear fetches (after Jimenez and Pettineo).
// Sharper than bilinear when enlarging and free of its diamond artefacts.
vec4 sampleCatmullRom(vec2 uv)
{
	vec2 samplePos = uv * u_imageSize.xy;
	vec2 texPos1 = floor(samplePos - 0.5) + 0.5;
	vec2 f = samplePos - texPos1;

	vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	vec2 w3 = f * f * (-0.5 + 0.5 * f);

	vec2 w12 = w1 + w2;
	vec2 offset12 = w2 / w12;

	vec2 texPos0  = (texPos1 - 1.0) * u_imageSize.zw;
	vec2 texPos3  = (texPos1 + 2.0) * u_imageSize.zw;
	vec2 texPos12 = (texPos1 + offset12) * u_imageSize.zw;

	vec4 result = vec4_splat(0.0);
	result += texture2DLod(s_tex, vec2(texPos0.x,  texPos0.y),  0.0) * w0.x  * w0.y;
	result += texture2DLod(s_tex, vec2(texPos12.x, texPos0.y),  0.0) * w12.x * w0.y;
	result += texture2DLod(s_tex, vec2(texPos3.x,  texPos0.y),  0.0) * w3.x  * w0.y;
	result += texture2DLod(s_tex, vec2(texPos0.x,  texPos12.y), 0.0) * w0.x  * w12.y;
	result += texture2DLod(s_tex, vec2(texPos12.x, texPos12.y), 0.0) * w12.x * w12.y;
	result += texture2DLod(s_tex, vec2(texPos3.x,  texPos12.y), 0.0) * w3.x  * w12.y;
	result += texture2DLod(s_tex, vec2(texPos0.x,  texPos3.y),  0.0) * w0.x  * w3.y;
	result += texture2DLod(s_tex, vec2(texPos12.x, texPos3.y),  0.0) * w12.x * w3.y;
	result += texture2DLod(s_tex, vec2(texPos3.x,  texPos3.y),  0.0) * w3.x  * w3.y;
	return clamp(result, 0.0, 1.0);
}

// Nearest-neighbour look with anti-aliased pixel edges: every source pixel
// stays a flat square, and only the one-output-pixel border between two
// squares is blended, so uneven scale factors do not shimmer.
vec4 samplePixelSharp(vec2 uv)
{
	vec2 px = uv * u_imageSize.xy;
	vec2 seam = floor(px + 0.5);
	vec2 perPixel = max(fwidth(px), vec2_splat(1.0e-5));
	px = seam + clamp((px - seam) / perPixel, -0.5, 0.5);
	return texture2DLod(s_tex, px * u_imageSize.zw, 0.0);
}

void main()
{
	vec4 texel = u_imageParams.z > 0.5 ? samplePixelSharp(v_texcoord0) : sampleCatmullRom(v_texcoord0);
	float alpha = texel.a * u_imageParams.x;
	gl_FragColor = vec4(toLinear(texel.rgb) * u_imageParams.y * alpha, alpha);
}
