#version 450
invariant gl_Position;

layout(set = 0, binding = 0, std430) readonly buffer OutPos {
    vec4 pos[];
};

void main() {
    gl_Position = pos[gl_VertexIndex];
}
