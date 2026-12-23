$input v_texcoord0

// Draws a display-encoded picture with straight alpha into the linear,
// premultiplied working space, with a choice of scaling filter.

#include <bgfx_shader.sh>
#include "common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_imageSize;   // xy: texture size in pixels, zw: 1 / size
uniform vec4 u_imageParams; // x: opacity, y: brightness, z: filter (0 smooth, 1 pixel-sharp), w: desaturate 0 to 1
uniform vec4 u_imageTint;   // rgb: a display color, a: how far the picture becomes that color (0 to 1); alpha is kept
uniform vec4 u_imageEffect; // xy: motion blur vector in texture coordinates, z: glitch amount 0 to 1 (negative: color split only), w: glitch seed
uniform vec4 u_imageBounds; // xy: least, zw: greatest texture coordinate that may be read (the picture without its trimmed edges)

// One reading of the picture, never from outside its usable part: a slide, a
// blur or a filter that reaches past the edge repeats the edge, and so never
// brings back a strip that was trimmed off (a game's HUD).
vec4 pictureAt(vec2 uv)
{
	return texture2DLod(s_tex, clamp(uv, u_imageBounds.xy, u_imageBounds.zw), 0.0);
}

float hash11(float n)
{
	return fract(sin(n * 12.9898) * 43758.5453);
}

// Motion blur for whip pans: the picture averaged along its direction of travel.
vec4 sampleMotion(vec2 uv)
{
	vec4 sum = vec4_splat(0.0);
	for (int i = 0; i < 16; i++)
	{
		float t = (float(i) + 0.5) / 16.0 - 0.5;
		sum += pictureAt(uv + u_imageEffect.xy * t);
	}
	return sum / 16.0;
}

// Digital glitch: horizontal bands jump sideways and the color channels separate.
vec4 sampleGlitch(vec2 uv)
{
	float amount = abs(u_imageEffect.z);
	float band = floor(uv.y * 18.0) + u_imageEffect.w * 7.0;
	float jump = (u_imageEffect.z > 0.0 && hash11(band) > 0.55) ? (hash11(band + 31.0) - 0.5) * 0.25 * amount : 0.0;
	vec2 p = vec2(uv.x + jump, uv.y);
	float split = (u_imageEffect.z > 0.0 ? 0.012 : 0.03) * amount;
	vec4 center = pictureAt(p);
	float red  = pictureAt(p + vec2(split, 0.0)).r;
	float blue = pictureAt(p - vec2(split, 0.0)).b;
	return vec4(red, center.g, blue, center.a);
}

// Catmull-Rom filtering in nine bilinear fetches (after Jimenez and Pettineo).
// Sharper than bilinear when enlarging and free of its diamond artifacts.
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
	result += pictureAt(vec2(texPos0.x,  texPos0.y)) * w0.x  * w0.y;
	result += pictureAt(vec2(texPos12.x, texPos0.y)) * w12.x * w0.y;
	result += pictureAt(vec2(texPos3.x,  texPos0.y)) * w3.x  * w0.y;
	result += pictureAt(vec2(texPos0.x,  texPos12.y)) * w0.x  * w12.y;
	result += pictureAt(vec2(texPos12.x, texPos12.y)) * w12.x * w12.y;
	result += pictureAt(vec2(texPos3.x,  texPos12.y)) * w3.x  * w12.y;
	result += pictureAt(vec2(texPos0.x,  texPos3.y)) * w0.x  * w3.y;
	result += pictureAt(vec2(texPos12.x, texPos3.y)) * w12.x * w3.y;
	result += pictureAt(vec2(texPos3.x,  texPos3.y)) * w3.x  * w3.y;
	return clamp(result, 0.0, 1.0);
}

// Nearest-neighbor look with anti-aliased pixel edges: every source pixel
// stays a flat square, and only the one-output-pixel border between two
// squares is blended, so uneven scale factors do not shimmer.
vec4 samplePixelSharp(vec2 uv)
{
	vec2 px = uv * u_imageSize.xy;
	vec2 seam = floor(px + 0.5);
	vec2 perPixel = max(fwidth(px), vec2_splat(1.0e-5));
	px = seam + clamp((px - seam) / perPixel, -0.5, 0.5);
	return pictureAt(px * u_imageSize.zw);
}

void main()
{
	vec4 texel;
	if (u_imageEffect.z != 0.0)
	{
		texel = sampleGlitch(v_texcoord0);
	}
	else if (abs(u_imageEffect.x) + abs(u_imageEffect.y) > 0.0)
	{
		texel = sampleMotion(v_texcoord0);
	}
	else if (u_imageParams.z > 0.5)
	{
		texel = samplePixelSharp(v_texcoord0);
	}
	else
	{
		texel = sampleCatmullRom(v_texcoord0);
	}
	vec3 color = texel.rgb;
	float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
	color = clamp(mix(color, vec3_splat(luma), u_imageParams.w), 0.0, 1.0);
	color = mix(color, u_imageTint.rgb, u_imageTint.a);
	float alpha = texel.a * u_imageParams.x;
	gl_FragColor = vec4(toLinear(color) * u_imageParams.y * alpha, alpha);
}
