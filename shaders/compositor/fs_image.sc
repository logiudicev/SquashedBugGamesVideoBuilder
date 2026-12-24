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

// The bent, turned and broken picture (transitions, camera moves, shot
// effects). All zero but u_warpFrame for a plain one.
uniform vec4 u_warpFrame; // xy: corner, zw: size of the part shown, in texture coordinates
uniform vec4 u_warp;      // x: turn in radians, y: blur along a turn, z: blur toward the middle, w: swirl in radians
uniform vec4 u_warpBreak; // x: square pixels across the height (0: none), y: worn tape 0 to 1, z: shatter 0 to 1, w: above 0: mirror at the edges
uniform vec4 u_warpRing;  // x: ring radius in heights, y: ring strength, z: width / height of the target (0: nothing is warped), w: seed
uniform vec4 u_warpLook;  // x: comic print 0 to 1, y: one color 0 to 1
uniform vec4 u_warpColor; // the color kept by "one color"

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

vec2 hash22(vec2 p)
{
	return fract(sin(vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)))) * 43758.5453);
}

// Beyond the usable picture, its reflection.
vec2 mirrored(vec2 uv)
{
	vec2 low = u_imageBounds.xy;
	vec2 size = max(u_imageBounds.zw - low, vec2_splat(1.0e-5));
	vec2 t = (uv - low) / size;
	t = abs(t - 2.0 * floor(t * 0.5 + 0.5));
	return low + t * size;
}

// Where in the picture the point `q` (0 to 1 across what is shown) is read;
// `t` from -0.5 to 0.5 runs along the blur.
vec2 warped(vec2 q, float t)
{
	float aspect = u_warpRing.z;
	if (u_warpBreak.x > 0.0)
	{
		vec2 squares = vec2(floor(u_warpBreak.x * aspect + 0.5), u_warpBreak.x);
		q = (floor(q * squares) + 0.5) / squares;
	}
	if (u_warpBreak.y > 0.0)
	{
		float row = floor(q.y * 140.0);
		float tear = hash11(floor(q.y * 9.0) + u_warpRing.w * 3.0);
		q.x += u_warpBreak.y * (0.006 * (hash11(row + u_warpRing.w) - 0.5) + (tear > 0.72 ? 0.10 * (tear - 0.86) : 0.0));
		// The band where the heads switch, rolling upward.
		float roll = fract(q.y + u_warpRing.w * 0.031);
		q.x += u_warpBreak.y * 0.05 * smoothstep(0.93, 1.0, roll);
	}
	if (u_imageEffect.z > 0.0)
	{
		float band = floor(q.y * 18.0) + u_imageEffect.w * 7.0;
		q.x += hash11(band) > 0.55 ? (hash11(band + 31.0) - 0.5) * 0.25 * u_imageEffect.z : 0.0;
	}
	vec2 p = vec2((q.x - 0.5) * aspect, q.y - 0.5);
	if (u_warpBreak.z > 0.0)
	{
		// Shards: the nearest of a loose grid of points owns the place.
		vec2 g = p * 5.0;
		vec2 base = floor(g);
		float nearest = 1.0e6;
		vec2 owner = base;
		for (int j = -1; j <= 1; j++)
		{
			for (int i = -1; i <= 1; i++)
			{
				vec2 cell = base + vec2(float(i), float(j));
				vec2 away = cell + hash22(cell) - g;
				float d = dot(away, away);
				if (d < nearest) { nearest = d; owner = cell; }
			}
		}
		vec2 chance = hash22(owner + 17.0) - 0.5;
		vec2 middle = (owner + 0.5) / 5.0;
		float turn = chance.x * 2.2 * u_warpBreak.z;
		vec2 r = p - middle;
		p = middle + vec2(r.x * cos(turn) - r.y * sin(turn), r.x * sin(turn) + r.y * cos(turn));
		p -= (middle * 0.6 + chance * 0.7) * u_warpBreak.z;
	}
	float d = length(p);
	if (u_warpRing.y > 0.0)
	{
		float off = (d - u_warpRing.x) * 9.0;
		p -= p / max(d, 1.0e-4) * u_warpRing.y * exp(-off * off) * (off < 0.0 ? 1.0 : 0.6);
	}
	float inner = clamp(1.0 - d / 0.95, 0.0, 1.0);
	float angle = u_warp.x + u_warp.y * t + u_warp.w * inner * inner;
	float s = sin(angle), c = cos(angle);
	p = vec2(p.x * c + p.y * s, p.y * c - p.x * s);
	p *= 1.0 + u_warp.z * t;
	return u_warpFrame.xy + (vec2(p.x / aspect, p.y) + 0.5) * u_warpFrame.zw;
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

vec2 atEdge(vec2 uv)
{
	return u_warpBreak.w > 0.0 ? mirrored(uv) : uv;
}

vec4 sampleWarped(vec2 q, vec2 pixel)
{
	float split = 0.03 * abs(u_imageEffect.z) + 0.006 * u_warpBreak.y;
	bool blurred = abs(u_imageEffect.x) + abs(u_imageEffect.y) + abs(u_warp.y) + abs(u_warp.z) > 0.0;
	// (One way out, at the end: the Windows shader compiler takes an early
	// return for a value that was never set.)
	vec4 sum = vec4_splat(0.0);
	if (!blurred && split <= 0.0)
	{
		vec2 still = atEdge(warped(q, 0.0));
		if (u_imageParams.z > 0.5 && u_warpBreak.x <= 0.0 && u_warpBreak.z <= 0.0)
		{
			sum = samplePixelSharp(still);
		}
		else
		{
			sum = sampleCatmullRom(still);
		}
	}
	else
	{
		// Each pixel starts at a place of its own along the blur: a long streak
		// is then smooth, instead of twenty faint copies.
		float start = hash11(dot(floor(pixel), vec2(0.0671, 0.00584)));
		for (int i = 0; i < 20; i++)
		{
			float t = blurred ? (float(i) + start) / 20.0 - 0.5 : 0.0;
			vec2 uv = warped(q, t) + u_imageEffect.xy * t;
			vec4 middle = pictureAt(atEdge(uv));
			middle.r = pictureAt(atEdge(uv + vec2(split, 0.0))).r;
			middle.b = pictureAt(atEdge(uv - vec2(split, 0.0))).b;
			sum += middle / 20.0;
		}
	}
	return sum;
}

void main()
{
	vec4 texel;
	vec2 shown = (v_texcoord0 - u_warpFrame.xy) / max(abs(u_warpFrame.zw), vec2_splat(1.0e-6));
	if (u_warpRing.z > 0.0)
	{
		texel = sampleWarped(shown, gl_FragCoord.xy);
	}
	else if (u_imageEffect.z != 0.0)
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
	if (u_warpBreak.y > 0.0)
	{
		// Tape: lines, noise and a little less color.
		float streak = 0.5 + 0.5 * sin(shown.y * 3.14159 * 480.0);
		float noise = hash11(dot(floor(shown * vec2(320.0, 240.0)), vec2(1.0, 57.0)) * 0.013 + u_warpRing.w) - 0.5;
		color = mix(color, vec3_splat(luma), 0.25 * u_warpBreak.y);
		color = clamp(color * (1.0 - 0.18 * u_warpBreak.y * streak) + 0.12 * u_warpBreak.y * noise, 0.0, 1.0);
	}
	if (u_warpLook.x > 0.0)
	{
		// Comic print: few flat colors, and dots that grow with the shade.
		// (Only the shade is stepped: stepping each color would tint the greys.)
		float shade = floor(clamp((luma - 0.5) * 1.3 + 0.58, 0.0, 1.0) * 5.0 + 0.5) / 5.0;
		vec3 flatColor = clamp(vec3_splat(shade) + (color - vec3_splat(luma)) * 1.6, 0.0, 1.0);
		vec2 g = vec2(shown.x * u_warpRing.z, shown.y) * 95.0;
		g = vec2(g.x + g.y, g.y - g.x) * 0.7071;
		float dotSize = 0.72 * sqrt(clamp(1.0 - luma, 0.0, 1.0));
		float ink = smoothstep(0.0, 0.18, dotSize - length(fract(g) - 0.5) - 0.12);
		color = mix(color, flatColor * (1.0 - 0.55 * ink), u_warpLook.x);
	}
	if (u_warpLook.y > 0.0)
	{
		// How far the color leans the way of the one kept.
		vec3 lean = color - vec3_splat(luma);
		vec3 wanted = u_warpColor.rgb - vec3_splat(dot(u_warpColor.rgb, vec3(0.2126, 0.7152, 0.0722)));
		float same = dot(lean, wanted) / max(length(lean) * length(wanted), 1.0e-4);
		float keepIt = smoothstep(0.88, 0.96, same) * smoothstep(0.06, 0.18, length(lean));
		vec3 grey = vec3_splat(clamp((luma - 0.5) * 1.15 + 0.5, 0.0, 1.0));
		color = mix(color, mix(grey, clamp(color * 1.1, 0.0, 1.0), keepIt), u_warpLook.y);
	}
	color = mix(color, u_imageTint.rgb, u_imageTint.a);
	float alpha = texel.a * u_imageParams.x;
	gl_FragColor = vec4(toLinear(color) * u_imageParams.y * alpha, alpha);
}
