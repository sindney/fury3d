struct VisibilityVertex
{
	vec4 view;
	vec4 clip;
	float viewDepth;
	vec3 weights;
};

int VisibilityClipPolygon(VisibilityVertex input[3], float nearDistance, out VisibilityVertex output[4])
{
	int count = 0;
	for (int i = 0; i < 3; ++i)
	{
		VisibilityVertex a = input[i];
		VisibilityVertex b = input[(i + 1) % 3];
		float da = a.viewDepth - nearDistance;
		float db = b.viewDepth - nearDistance;
		bool insideA = da >= 0.0;
		bool insideB = db >= 0.0;
		if (insideA)
			output[count++] = a;
		if (insideA != insideB)
		{
			float t = da / (da - db);
			VisibilityVertex v;
			v.view = mix(a.view, b.view, t);
			v.clip = mix(a.clip, b.clip, t);
			v.viewDepth = -v.view.z;
			v.weights = mix(a.weights, b.weights, t);
			output[count++] = v;
		}
	}
	return count;
}

int VisibilityTransformClip(vec3 p0, vec3 p1, vec3 p2, mat4 modelView,
	mat4 projection, float nearDistance, out VisibilityVertex output[6])
{
	vec3 positions[3] = vec3[3](p0, p1, p2);
	VisibilityVertex input[3];
	for (int i = 0; i < 3; ++i)
	{
		input[i].view = modelView * vec4(positions[i], 1.0);
		input[i].clip = projection * input[i].view;
		input[i].viewDepth = -input[i].view.z;
		input[i].weights = vec3(i == 0 ? 1.0 : 0.0, i == 1 ? 1.0 : 0.0, i == 2 ? 1.0 : 0.0);
	}
	VisibilityVertex polygon[4];
	int count = VisibilityClipPolygon(input, nearDistance, polygon);
	if (count < 3)
		return 0;
	output[0] = polygon[0];
	output[1] = polygon[1];
	output[2] = polygon[2];
	if (count == 4)
	{
		output[3] = polygon[0];
		output[4] = polygon[2];
		output[5] = polygon[3];
		return 2;
	}
	return 1;
}

vec2 VisibilityViewport(vec4 clip, float width, float height, bool yDown)
{
	vec2 ndc = clip.xy / clip.w;
	vec2 p = (ndc * 0.5 + 0.5) * vec2(width, height);
	if (yDown)
		p.y = height - p.y;
	return p;
}

float VisibilitySignedArea(vec4 a, vec4 b, vec4 c)
{
	vec2 pa = a.xy / a.w;
	vec2 pb = b.xy / b.w;
	vec2 pc = c.xy / c.w;
	return (pb.x - pa.x) * (pc.y - pa.y) - (pb.y - pa.y) * (pc.x - pa.x);
}

bool VisibilityBarycentric(vec2 p, vec2 a, vec2 b, vec2 c, out float weights[3])
{
	float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	if (area == 0.0)
		return false;
	float edge0 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
	float edge1 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
	float edge2 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
	float coverage2 = edge2 / area;
	weights[0] = edge0 / area;
	weights[1] = edge1 / area;
	weights[2] = 1.0 - weights[0] - weights[1];
	bool included0 = weights[0] > 0.0 || (weights[0] == 0.0
		&& (((c.y - b.y) == 0.0 && (c.x - b.x) * area > 0.0) || (c.y - b.y) * area > 0.0));
	bool included1 = weights[1] > 0.0 || (weights[1] == 0.0
		&& (((a.y - c.y) == 0.0 && (a.x - c.x) * area > 0.0) || (a.y - c.y) * area > 0.0));
	bool included2 = coverage2 > 0.0 || (coverage2 == 0.0
		&& (((b.y - a.y) == 0.0 && (b.x - a.x) * area > 0.0) || (b.y - a.y) * area > 0.0));
	return included0 && included1 && included2;
}

float VisibilityPerspectiveValue(float values[3], float weights[3], float clipW[3])
{
	float numerator = 0.0;
	float denominator = 0.0;
	for (int i = 0; i < 3; ++i)
	{
		float inverseW = 1.0 / clipW[i];
		numerator += weights[i] * values[i] * inverseW;
		denominator += weights[i] * inverseW;
	}
	return numerator / denominator;
}

void VisibilityOriginalWeights(VisibilityVertex vertices[3], float bary[3], out float weights[3])
{
	float denominator = 0.0;
	weights[0] = weights[1] = weights[2] = 0.0;
	for (int corner = 0; corner < 3; ++corner)
	{
		float perspective = bary[corner] / vertices[corner].clip.w;
		denominator += perspective;
		for (int original = 0; original < 3; ++original)
			weights[original] += perspective * vertices[corner].weights[original];
	}
	for (int original = 0; original < 3; ++original)
		weights[original] /= denominator;
}
