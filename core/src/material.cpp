#include "text3d/material.hpp"

namespace text3d {

ColorRGBA face_color(const FaceColors& colors, FaceId face) {
    switch (face.group) {
        case FaceGroup::Front:
            return colors.front;
        case FaceGroup::FrontBevel:
        case FaceGroup::BackBevel:
            return colors.bevel;
        case FaceGroup::Side:
            return colors.side;
        case FaceGroup::Back:
            return colors.back;
    }
    return colors.front;
}

void apply_face_colors(TriangleList& tris, const FaceColors& colors) {
    for (auto& v : tris) v.color = face_color(colors, v.face);
}

}  // namespace text3d
