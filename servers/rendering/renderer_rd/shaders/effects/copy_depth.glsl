#[vertex]

#version 450

#VERSION_DEFINES

layout(push_constant, std430) uniform Params {
	vec4 rect; // Position and size.
}
params;

void main() {
	const vec2 base_arr[6] = vec2[](vec2(0.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(1.0, 0.0));
	vec2 position = params.rect.xy + base_arr[gl_VertexIndex] * params.rect.zw;
	gl_Position = vec4(position * 2.0 - 1.0, 0.0, 1.0);
}

#[fragment]

#version 450

#VERSION_DEFINES

layout(set = 0, binding = 0) uniform sampler2D source_depth;

void main() {
	// The source and the destination have the same layout.
	gl_FragDepth = texelFetch(source_depth, ivec2(gl_FragCoord.xy), 0).r;
}
