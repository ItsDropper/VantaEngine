#pragma once

namespace vanta::renderer
{
// Submitted meshes follow the glTF/OBJ convention: indices are counter-clockwise
// when cross(b - a, c - a) points out of the surface. The camera and projection are
// left-handed (Mat4::LookAtLH, Mat4::Perspective), which presents such a front face
// clockwise on screen. Both backends must use this value for back-face culling.
inline constexpr bool kFrontFaceIsCounterClockwiseOnScreen = false;
} // namespace vanta::renderer
