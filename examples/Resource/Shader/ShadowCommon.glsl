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

vec4 ShadowAtlasPointFaceRect(sampler2D shadowAtlas, vec4 blockRect, int face)
{
	vec2 gutter = vec2(2.0) / vec2(textureSize(shadowAtlas, 0));
	vec2 expandedOrigin = blockRect.xy - gutter;
	vec2 pitch = (blockRect.zw + 2.0 * gutter) / vec2(3.0, 2.0);
	vec2 faceOffset = vec2(float(face % 3), float(face / 3));
	return vec4(expandedOrigin + faceOffset * pitch + gutter, pitch - 2.0 * gutter);
}

float ShadowDepthAtlas(sampler2D shadowAtlas, vec4 rect, vec2 uv)
{
	ivec2 atlasSize = textureSize(shadowAtlas, 0);
	ivec2 origin = ivec2(round(rect.xy * vec2(atlasSize)));
	ivec2 tileSize = ivec2(round(rect.zw * vec2(atlasSize)));
	vec2 p = vec2(origin) + uv * vec2(tileSize) - 0.5;
	ivec2 b = ivec2(floor(p));
	vec2 f = fract(p);
	ivec2 minTexel = origin - ivec2(2);
	ivec2 maxTexel = origin + tileSize + ivec2(1);
	ivec2 b00 = clamp(b, minTexel, maxTexel);
	ivec2 b10 = clamp(b + ivec2(1, 0), minTexel, maxTexel);
	ivec2 b01 = clamp(b + ivec2(0, 1), minTexel, maxTexel);
	ivec2 b11 = clamp(b + ivec2(1, 1), minTexel, maxTexel);
	float d00 = texelFetch(shadowAtlas, b00, 0).r;
	float d10 = texelFetch(shadowAtlas, b10, 0).r;
	float d01 = texelFetch(shadowAtlas, b01, 0).r;
	float d11 = texelFetch(shadowAtlas, b11, 0).r;
	return mix(mix(d00, d10, f.x), mix(d01, d11, f.x), f.y);
}

int ShadowAtlasPointFace(vec3 dir, out vec2 uv)
{
	vec3 ad = abs(dir);
	if (ad.x >= ad.y && ad.x >= ad.z)
	{
		if (dir.x >= 0.0)
		{
			uv = vec2(-dir.z, -dir.y) / max(ad.x, 1e-6) * 0.5 + 0.5;
			return 0;
		}
		uv = vec2(dir.z, -dir.y) / max(ad.x, 1e-6) * 0.5 + 0.5;
		return 1;
	}
	if (ad.y >= ad.z)
	{
		if (dir.y >= 0.0)
		{
			uv = vec2(dir.x, dir.z) / max(ad.y, 1e-6) * 0.5 + 0.5;
			return 2;
		}
		uv = vec2(dir.x, -dir.z) / max(ad.y, 1e-6) * 0.5 + 0.5;
		return 3;
	}
	if (dir.z >= 0.0)
	{
		uv = vec2(dir.x, -dir.y) / max(ad.z, 1e-6) * 0.5 + 0.5;
		return 4;
	}
	uv = vec2(-dir.x, -dir.y) / max(ad.z, 1e-6) * 0.5 + 0.5;
	return 5;
}
