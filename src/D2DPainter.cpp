#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "Factories.hpp"
#include "GlyphCache.hpp"

#include "D2DPainter.hpp"

namespace {
ImU32 to_imgui_color(unsigned int argb) {
    auto a = (argb >> 24) & 0xFF;
    auto r = (argb >> 16) & 0xFF;
    auto g = (argb >> 8) & 0xFF;
    auto b = argb & 0xFF;
    return IM_COL32(r, g, b, a);
}

float to_radians(float degrees) {
    return degrees * (std::numbers::pi_v<float> / 180.0f);
}

// Same clamping as the Direct2D version. False when there is nothing to draw.
bool normalize_angles(float& startAngle, float& sweepAngle) {
    if (startAngle < 0) {
        startAngle += 360.0f;
    }
    startAngle = std::clamp(startAngle, 0.0f, 360.0f);
    sweepAngle = std::clamp(sweepAngle, 0.0f, 360.0f);
    return sweepAngle != 0.0f;
}

// Clockwise covers [start, start + sweep], counterclockwise [start - sweep, start] (radians, y down).
std::pair<float, float> arc_range(float startAngle, float sweepAngle, bool clockwise) {
    auto a0 = clockwise ? startAngle : startAngle - sweepAngle;
    return {to_radians(a0), to_radians(a0 + sweepAngle)};
}

// ImGui's anti-aliased fill needs clockwise points.
void fill_path(ImDrawList* dl, ImU32 col, bool convex) {
    auto& path = dl->_Path;
    if (path.Size < 3) {
        path.Size = 0;
        return;
    }

    float twice_area = 0.0f;
    for (int i = 0; i < path.Size; i++) {
        const auto& p = path[i];
        const auto& q = path[(i + 1) % path.Size];
        twice_area += p.x * q.y - q.x * p.y;
    }
    if (twice_area < 0.0f) {
        std::reverse(path.begin(), path.end());
    }

    if (convex) {
        dl->PathFillConvex(col);
    } else {
        dl->PathFillConcave(col);
    }
}
} // namespace

D2DPainter::D2DPainter(int width, int height) : m_width{width}, m_height{height} {
}

void D2DPainter::text(std::shared_ptr<D2DFont>& font, const std::string& text, float x, float y, unsigned int color) {
    auto shaped = font->shape(text);
    GlyphCache::get().draw(dwrite_factory(), *shaped, m_drawlist, x, y, to_imgui_color(color));
}

void D2DPainter::fill_rect(float x, float y, float w, float h, unsigned int color) {
    m_drawlist->AddRectFilled({x, y}, {x + w, y + h}, to_imgui_color(color));
}

void D2DPainter::outline_rect(float x, float y, float w, float h, float thickness, unsigned int color) {
    // Not AddRect(): it moves the edges half a pixel inward, Direct2D centers the stroke on them.
    m_drawlist->PathRect({x, y}, {x + w, y + h});
    m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_Closed);
}

void D2DPainter::rounded_rect_path(float x, float y, float w, float h, float radiusX, float radiusY) {
    auto rx = std::clamp(radiusX, 0.0f, w / 2.0f);
    auto ry = std::clamp(radiusY, 0.0f, h / 2.0f);

    if (rx <= 0.0f || ry <= 0.0f) {
        m_drawlist->PathRect({x, y}, {x + w, y + h});
        return;
    }

    constexpr auto pi = std::numbers::pi_v<float>;
    const ImVec2 radius{rx, ry};
    m_drawlist->PathEllipticalArcTo({x + rx, y + ry}, radius, 0.0f, pi, pi * 1.5f);
    m_drawlist->PathEllipticalArcTo({x + w - rx, y + ry}, radius, 0.0f, pi * 1.5f, pi * 2.0f);
    m_drawlist->PathEllipticalArcTo({x + w - rx, y + h - ry}, radius, 0.0f, 0.0f, pi * 0.5f);
    m_drawlist->PathEllipticalArcTo({x + rx, y + h - ry}, radius, 0.0f, pi * 0.5f, pi);
}

void D2DPainter::rounded_rect(float x, float y, float w, float h, float radiusX, float radiusY, float thickness, unsigned int color) {
    rounded_rect_path(x, y, w, h, radiusX, radiusY);
    m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_Closed);
}

void D2DPainter::fill_rounded_rect(float x, float y, float w, float h, float radiusX, float radiusY, unsigned int color) {
    rounded_rect_path(x, y, w, h, radiusX, radiusY);
    fill_path(m_drawlist, to_imgui_color(color), true);
}

void D2DPainter::quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, float thickness, unsigned int color) {
    m_drawlist->PathLineTo({x1, y1});
    m_drawlist->PathLineTo({x2, y2});
    m_drawlist->PathLineTo({x3, y3});
    m_drawlist->PathLineTo({x4, y4});
    m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_Closed);
}

void D2DPainter::fill_quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, unsigned int color) {
    // Direct2D fills any quad, so don't assume it is convex.
    m_drawlist->PathLineTo({x1, y1});
    m_drawlist->PathLineTo({x2, y2});
    m_drawlist->PathLineTo({x3, y3});
    m_drawlist->PathLineTo({x4, y4});
    fill_path(m_drawlist, to_imgui_color(color), false);
}

void D2DPainter::line(float x1, float y1, float x2, float y2, float thickness, unsigned int color) {
    // Not AddLine(): it shifts the line by half a pixel.
    m_drawlist->PathLineTo({x1, y1});
    m_drawlist->PathLineTo({x2, y2});
    m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_None);
}

void D2DPainter::image(std::shared_ptr<D2DImage>& image, float x, float y, float alpha) {
    auto [w, h] = image->size();
    this->image(image, x, y, (float)w, (float)h, alpha);
}

void D2DPainter::image(std::shared_ptr<D2DImage>& image, float x, float y, float w, float h, float alpha) {
    auto a = (unsigned int)(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    m_drawlist->AddImage(image->texture(), {x, y}, {x + w, y + h}, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32(255, 255, 255, a));
}

void D2DPainter::fill_circle(float centerX, float centerY, float radius, unsigned int color) {
    fill_circle(centerX, centerY, radius, radius, color);
}

void D2DPainter::fill_circle(float centerX, float centerY, float radiusX, float radiusY, unsigned int color) {
    m_drawlist->AddEllipseFilled({centerX, centerY}, {radiusX, radiusY}, to_imgui_color(color));
}

void D2DPainter::circle(float centerX, float centerY, float radius, float thickness, unsigned int color) {
    circle(centerX, centerY, radius, radius, thickness, color);
}

void D2DPainter::circle(float centerX, float centerY, float radiusX, float radiusY, float thickness, unsigned int color) {
    m_drawlist->AddEllipse({centerX, centerY}, {radiusX, radiusY}, to_imgui_color(color), 0.0f, 0, thickness);
}

void D2DPainter::pie(float centerX, float centerY, float radius, float startAngle, float sweepAngle, float thickness,
    unsigned int color, bool clockwise) {
    if (!normalize_angles(startAngle, sweepAngle)) {
        return;
    }
    if (sweepAngle == 360.0f) {
        if (thickness == 0) {
            return fill_circle(centerX, centerY, radius, color);
        }
        return circle(centerX, centerY, radius, thickness, color);
    }

    auto [a0, a1] = arc_range(startAngle, sweepAngle, clockwise);
    m_drawlist->PathLineTo({centerX, centerY});
    m_drawlist->PathArcTo({centerX, centerY}, radius, a0, a1);

    if (thickness == 0) {
        fill_path(m_drawlist, to_imgui_color(color), sweepAngle <= 180.0f);
    } else {
        m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_Closed);
    }
}

void D2DPainter::ring(float centerX, float centerY, float outerRadius, float innerRadius, float thickness, unsigned int color) {
    auto col = to_imgui_color(color);

    if (thickness == 0) {
        // Filled: a circle stroked as wide as the ring, segmented for the outer radius.
        auto segments = m_drawlist->_CalcCircleAutoSegmentCount(outerRadius);
        m_drawlist->AddCircle({centerX, centerY}, (outerRadius + innerRadius) / 2.0f, col, segments, outerRadius - innerRadius);
    } else {
        m_drawlist->AddCircle({centerX, centerY}, outerRadius, col, 0, thickness);
        m_drawlist->AddCircle({centerX, centerY}, innerRadius, col, 0, thickness);
    }
}

void D2DPainter::ring(float centerX, float centerY, float outerRadius, float innerRadius, float startAngle, float sweepAngle,
    float thickness, unsigned int color, bool clockwise) {
    if (!normalize_angles(startAngle, sweepAngle)) {
        return;
    }
    if (sweepAngle == 360.0f) {
        return ring(centerX, centerY, outerRadius, innerRadius, thickness, color);
    }

    // Outer arc forward, inner arc back.
    auto [a0, a1] = arc_range(startAngle, sweepAngle, clockwise);
    m_drawlist->PathArcTo({centerX, centerY}, outerRadius, a0, a1);
    m_drawlist->PathArcTo({centerX, centerY}, innerRadius, a1, a0);

    if (thickness == 0) {
        fill_path(m_drawlist, to_imgui_color(color), false);
    } else {
        m_drawlist->PathStroke(to_imgui_color(color), thickness, ImDrawFlags_Closed);
    }
}
