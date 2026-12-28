#version 330

#ifdef VERTEX_SHADER
in vec3 vertex_position;
void main()
{
	gl_Position = vec4(vertex_position.xy, 1.0, 1.0);
}
#endif

#ifdef FRAGMENT_SHADER
void main()
{
}
#endif
