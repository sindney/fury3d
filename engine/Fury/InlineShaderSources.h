#ifndef _FURY_INLINE_SHADER_SOURCES_H_
#define _FURY_INLINE_SHADER_SOURCES_H_

namespace fury
{
	inline const char *DebugShaderVsSource = R"GLSL(#version 330
in vec3 vertex_position;
uniform mat4 projection_matrix;
uniform mat4 invert_view_matrix;
uniform mat4 world_matrix;
out vec4 out_overlay_depth;
void main() {
    vec4 view = invert_view_matrix * world_matrix * vec4(vertex_position, 1.0);
    vec4 clip = projection_matrix * view;
    out_overlay_depth = vec4(clip.xyw, -view.z);
    gl_Position = clip;
}
)GLSL";

	// The G-buffer stores linear view depth normalized by the far clip.
	// Projected coordinates match the G-buffer's texture orientation
	// even when the overlay target uses a different viewport transform.
	inline const char *DebugShaderDepthFsSource = R"GLSL(#version 330
in vec4 out_overlay_depth;
uniform sampler2D u_scene_depth;
uniform float u_depth_far;
bool scene_occludes_overlay() {
    if (u_depth_far <= 0.0) return false;
    vec2 uv = 0.5 + 0.5 * out_overlay_depth.xy / out_overlay_depth.z;
    float scene_depth = texture(u_scene_depth, uv).r * u_depth_far;
    return out_overlay_depth.w > scene_depth + 0.5;
}
)GLSL";

	inline const char *DebugShaderFsSource = R"GLSL(uniform vec3 color;
out vec4 fragment_output;
void main() {
    if (scene_occludes_overlay()) discard;
    fragment_output = vec4(color, 1.0);
}
)GLSL";

	inline const char *EditorGridVsSource = R"GLSL(#version 330
in vec3 vertex_position;
out vec2 out_uv;
void main() {
    out_uv = vertex_position.xy * 0.5 + 0.5;
    gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}
)GLSL";

	inline const char *EditorGridFsSource = R"GLSL(#version 330
in vec2 out_uv;
out vec4 fragment_output;
uniform sampler2D gbuffer_depth;
uniform mat4 projection_matrix;
uniform mat4 camera_world_matrix;
uniform vec3 camera_pos;
uniform float camera_far;
uniform int u_xray;
float gridLine(vec2 p, float cell) {
    vec2 q = p / cell;
    vec2 g = abs(fract(q - 0.5) - 0.5) / fwidth(q);
    return 1.0 - min(min(g.x, g.y), 1.0);
}
void main() {
    vec2 uv = out_uv;
    vec4 v = inverse(projection_matrix) * vec4(uv * 2.0 - 1.0, -1.0, 1.0);
    vec3 view_dir = normalize(v.xyz / v.w);
    vec3 rd = normalize((camera_world_matrix * vec4(view_dir, 0.0)).xyz);
    float safeY = abs(rd.y) < 1e-6 ? 1e-6 : rd.y;
    float t = -camera_pos.y / safeY;
    vec3 pw = camera_pos + rd * t;
    float minor = gridLine(pw.xz, 100.0);
    float major = gridLine(pw.xz, 1000.0);
    if (abs(rd.y) < 1e-6) discard;
    if (t <= 0.0) discard;
    vec3 cam_fwd = -normalize(camera_world_matrix[2].xyz);
    float grid_z = dot(pw - camera_pos, cam_fwd);
    if (u_xray == 0 && grid_z >= textureLod(gbuffer_depth, uv, 0.0).x * camera_far - 0.5) discard;
    float fade = 1.0 - clamp(grid_z / camera_far, 0.0, 1.0);
    fade *= fade;
    float a = max(minor * 0.3, major * 0.6) * fade;
    if (a < 0.004) discard;
    fragment_output = vec4(vec3(0.6) + major * 0.2, a);
}
)GLSL";
}

#endif
