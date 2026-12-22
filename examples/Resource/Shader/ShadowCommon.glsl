bool ShadowUvInside(vec2 uv)
{
	return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

float ShadowDepth2D(sampler2D shadowMap, vec2 uv)
{
	ivec2 size = textureSize(shadowMap, 0);
	vec2 p = uv * vec2(size) - 0.5;
	ivec2 b = ivec2(floor(p));
	vec2 f = fract(p);
	ivec2 b00 = clamp(b, ivec2(0), size - 1);
	ivec2 b10 = clamp(b + ivec2(1, 0), ivec2(0), size - 1);
	ivec2 b01 = clamp(b + ivec2(0, 1), ivec2(0), size - 1);
	ivec2 b11 = clamp(b + ivec2(1, 1), ivec2(0), size - 1);
	float d00 = texelFetch(shadowMap, b00, 0).r;
	float d10 = texelFetch(shadowMap, b10, 0).r;
	float d01 = texelFetch(shadowMap, b01, 0).r;
	float d11 = texelFetch(shadowMap, b11, 0).r;
	return mix(mix(d00, d10, f.x), mix(d01, d11, f.x), f.y);
}

float ShadowDepth2DArray(sampler2DArray shadowMap, vec2 uv, float layer)
{
	ivec2 size = textureSize(shadowMap, 0).xy;
	vec2 p = uv * vec2(size) - 0.5;
	ivec2 b = ivec2(floor(p));
	vec2 f = fract(p);
	ivec2 b00 = clamp(b, ivec2(0), size - 1);
	ivec2 b10 = clamp(b + ivec2(1, 0), ivec2(0), size - 1);
	ivec2 b01 = clamp(b + ivec2(0, 1), ivec2(0), size - 1);
	ivec2 b11 = clamp(b + ivec2(1, 1), ivec2(0), size - 1);
	int z = int(layer);
	float d00 = texelFetch(shadowMap, ivec3(b00, z), 0).r;
	float d10 = texelFetch(shadowMap, ivec3(b10, z), 0).r;
	float d01 = texelFetch(shadowMap, ivec3(b01, z), 0).r;
	float d11 = texelFetch(shadowMap, ivec3(b11, z), 0).r;
	return mix(mix(d00, d10, f.x), mix(d01, d11, f.x), f.y);
}
