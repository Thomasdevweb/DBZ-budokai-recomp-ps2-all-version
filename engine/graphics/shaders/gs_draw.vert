// GS primitive vertex stage: positions arrive already in normalised device
// coordinates (computed exactly on the CPU from 12.4 fixed point, see
// ps2_vk.cpp); colour, Z and texture coordinates are passed through for interpolation
// (linear in screen space: the GS divides S/Q, T/Q per pixel).
#version 450
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_col;
layout(location = 2) in float in_z;
layout(location = 3) in uint in_pid;
layout(location = 4) in vec3 in_stq;
layout(location = 0) out vec4 v_col;
layout(location = 1) out float v_z;
layout(location = 2) flat out uint v_pid;
layout(location = 3) out vec3 v_stq;
void main() {
    gl_Position = vec4(in_pos, 0.0, 1.0);
    v_col = in_col;
    v_z = in_z;
    v_pid = in_pid;
    v_stq = in_stq;
}
