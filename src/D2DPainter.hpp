#pragma once

#include <memory>
#include <string>
#include <tuple>

#include "imgui.h"

#include "D2DFont.hpp"
#include "D2DImage.hpp"

// Draws d2d commands into an ImGui draw list. Colors are 0xAARRGGBB, angles in degrees, clockwise.
class D2DPainter {
public:
    D2DPainter(int width, int height);

    void begin(ImDrawList* drawlist) { m_drawlist = drawlist; }
    void end() { m_drawlist = nullptr; }

    void text(std::shared_ptr<D2DFont>& font, const std::string& text, float x, float y, unsigned int color);
    void fill_rect(float x, float y, float w, float h, unsigned int color);
    void outline_rect(float x, float y, float w, float h, float thickness, unsigned int color);
    void rounded_rect(float x, float y, float w, float h, float radiusX, float radiusY, float thickness, unsigned int color);
    void fill_rounded_rect(float x, float y, float w, float h, float radiusX, float radiusY, unsigned int color);
    void quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, float thickness, unsigned int color);
    void fill_quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, unsigned int color);
    void line(float x1, float y1, float x2, float y2, float thickness, unsigned int color);
    void image(std::shared_ptr<D2DImage>& image, float x, float y, float alpha);
    void image(std::shared_ptr<D2DImage>& image, float x, float y, float w, float h, float alpha);
    void fill_circle(float centerX, float centerY, float radius, unsigned int color);
    void fill_circle(float centerX, float centerY, float radiusX, float radiusY, unsigned int color);
    void circle(float centerX, float centerY, float radius, float thickness, unsigned int color);
    void circle(float centerX, float centerY, float radiusX, float radiusY, float thickness, unsigned int color);
    void pie(float centerX, float centerY, float radius, float startAngle, float sweepAngle, float thickness, unsigned int color,
        bool clockwise);
    void ring(float centerX, float centerY, float outerRadius, float innerRadius, float thickness, unsigned int color);
    void ring(float centerX, float centerY, float outerRadius, float innerRadius, float startAngle, float sweepAngle, float thickness,
        unsigned int color, bool clockwise);

    auto surface_size() const { return std::make_tuple(m_width, m_height); }

private:
    void rounded_rect_path(float x, float y, float w, float h, float radiusX, float radiusY);

    ImDrawList* m_drawlist{};
    int m_width{};
    int m_height{};
};
