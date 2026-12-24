$input v_texcoord0

// Effects drawn over the whole frame: speed lines, glowing edges, splatter
// and light leaks. Output is linear and premultiplied, like everything else.

#include <bgfx_shader.sh>
#include "common.sh"

uniform vec4 u_overlay;      // x: kind (1 speed lines, 2 edges, 3 splatter, 4 light leak), y: amount 0 to 1, z: seed, w: width / height
uniform vec4 u_overlayColor; // display color

float hash21(vec2 p)
{
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

// Drops on a loose grid, growing until they cover everything.
float drops(vec2 p, float cells, float amount, float seed)
{
	vec2 g = p * cells;
	vec2 base = floor(g);
	float inside = 0.0;
	for (int j = -1; j <= 1; j++)
	{
		for (int i = -1; i <= 1; i++)
		{
			vec2 cell = base + vec2(float(i), float(j));
			vec2 at = cell + 0.5 + 0.7 * (vec2(hash21(cell + seed), hash21(cell + seed + 57.0)) - 0.5);
			vec2 away = g - at;
			// Uneven rims, so that a drop is no circle.
			float angle = atan2(away.y, away.x);
			float rim = 1.0 + 0.13 * sin(angle * 2.0 + 6.28 * hash21(cell + 9.0)) + 0.09 * sin(angle * 5.0 + 6.28 * hash21(cell + 21.0))
				+ 0.07 * sin(angle * 11.0 + 6.28 * hash21(cell + 33.0)) * sin(angle * 3.0 + 6.28 * hash21(cell + 45.0));
			float radius = amount * (0.35 + 1.0 * hash21(cell + seed + 13.0)) * rim;
			inside = max(inside, smoothstep(0.0, 0.05, radius - length(away)));
		}
	}
	return inside;
}

void main()
{
	float amount = u_overlay.y;
	vec2 p = v_texcoord0 - 0.5;
	p.x *= u_overlay.w;
	float reach = 0.5 * sqrt(u_overlay.w * u_overlay.w + 1.0);
	float alpha = 0.0;
	vec3 color = toLinear(u_overlayColor.rgb);
	if (u_overlay.x < 1.5)
	{
		float slice = floor((atan2(p.y, p.x) / 6.2831853 + 0.5) * 150.0);
		float along = fract((atan2(p.y, p.x) / 6.2831853 + 0.5) * 150.0);
		float chance = hash21(vec2(slice, u_overlay.z));
		float from = reach * (0.50 + 0.38 * hash21(vec2(slice, u_overlay.z + 3.0)));
		float d = length(p);
		float width = clamp((d - from) / reach * 2.2, 0.0, 1.0);
		float streak = smoothstep(0.0, 0.12, width - abs(along - 0.5) * 2.0);
		alpha = chance > 0.45 ? streak * 0.85 * amount : 0.0;
	}
	else if (u_overlay.x < 2.5)
	{
		vec2 e = abs(v_texcoord0 - 0.5) * 2.0;
		float edge = 1.0 - (1.0 - pow(e.x, 4.0)) * (1.0 - pow(e.y, 4.0));
		alpha = clamp(edge * amount, 0.0, 1.0);
	}
	else if (u_overlay.x < 3.5)
	{
		alpha = max(drops(p, 2.2, amount * 1.35, u_overlay.z), max(drops(p, 5.0, amount * 0.95, u_overlay.z + 100.0), drops(p, 12.0, amount * 0.8, u_overlay.z + 200.0)));
		// Darker drops on top of the lighter ones, so it is paint and not a flat shape.
		color *= 1.0 - 0.30 * drops(p, 3.1, amount * 0.75, u_overlay.z + 300.0) - 0.25 * drops(p, 8.0, amount * 0.6, u_overlay.z + 400.0);
		alpha = max(alpha, smoothstep(0.93, 1.0, amount));
	}
	else
	{
		// Two soft bands of light that cross the frame as the seed runs from 0 to 1.
		float x = p.x / u_overlay.w + 0.25 * p.y;
		float a = x - (u_overlay.z * 2.0 - 1.0);
		float b = x + 0.35 - (u_overlay.z * 1.5 - 0.75);
		float light = exp(-a * a * 14.0) + 0.6 * exp(-b * b * 40.0);
		vec3 warm = mix(vec3(1.0, 0.18, 0.03), vec3(1.0, 0.75, 0.35), clamp(light, 0.0, 1.0));
		// Added to the picture, as light is.
		gl_FragColor = vec4(warm * light * amount * 1.8, 0.0);
		return;
	}
	gl_FragColor = vec4(color * alpha, alpha);
}
