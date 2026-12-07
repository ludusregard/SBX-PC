#version 450
// Draw ID pass.

layout(push_constant) uniform Constants {
  uint id;
} constants;

layout(location = 0) out uint id;

void main() {
  id = constants.id;
}
