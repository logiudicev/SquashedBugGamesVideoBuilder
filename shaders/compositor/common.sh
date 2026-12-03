// Shared by the compositor's fragment shaders.
//
// The compositor works in linear light with premultiplied alpha. Pictures
// arrive display-encoded (the sRGB curve is used for both directions, so a
// picture that is only passed through comes out bit-identical).

vec3 toLinear(vec3 c)
{
	vec3 low  = c / 12.92;
	vec3 high = pow((max(c, vec3_splat(0.0)) + 0.055) / 1.055, vec3_splat(2.4));
	return mix(low, high, step(vec3_splat(0.04045), c));
}

vec3 toDisplay(vec3 c)
{
	c = max(c, vec3_splat(0.0));
	vec3 low  = c * 12.92;
	vec3 high = 1.055 * pow(c, vec3_splat(1.0 / 2.4)) - 0.055;
	return mix(low, high, step(vec3_splat(0.0031308), c));
}
