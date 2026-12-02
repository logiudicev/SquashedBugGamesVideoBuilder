$input v_texcoord0

// Draws text from three coverage masks packed into one texture:
// red = letter fill, green = outline, blue = shadow.

#include <bgfx_shader.sh>
#include "common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_textFill;    // display-encoded colour, straight alpha
uniform vec4 u_textOutline;
uniform vec4 u_textShadow;
uniform vec4 u_imageParams; // x: opacity

vec4 over(vec4 top, vec4 bottom)
{
	return top + bottom * (1.0 - top.a);
}

vec4 layer(vec4 colour, float coverage)
{
	float alpha = colour.a * coverage;
	return vec4(toLinear(colour.rgb) * alpha, alpha);
}

void main()
{
	vec3 masks = texture2D(s_tex, v_texcoord0).rgb;
	vec4 result = layer(u_textShadow, masks.b);
	result = over(layer(u_textOutline, masks.g), result);
	result = over(layer(u_textFill, masks.r), result);
	gl_FragColor = result * u_imageParams.x;
}
