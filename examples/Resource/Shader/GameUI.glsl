#version 330 core

#ifdef VERTEX_SHADER
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inUV;
uniform vec2 uTranslate;
uniform vec2 uViewport;
out vec4 vColor;
out vec2 vUV;
void main()
{
	vColor = inColor;
	vUV = inUV;
	vec2 p = inPos + uTranslate;
	vec2 clip = vec2(p.x / uViewport.x * 2.0 - 1.0, 1.0 - p.y / uViewport.y * 2.0);
	gl_Position = vec4(clip, 0.0, 1.0);
}
#endif

#ifdef FRAGMENT_SHADER
in vec4 vColor;
in vec2 vUV;
uniform sampler2D uTex;
uniform int uUseTexture;
out vec4 fragColor;
void main()
{
	vec4 t = (uUseTexture != 0) ? texture(uTex, vUV) : vec4(1.0);
	fragColor = vColor * t;
}
#endif
