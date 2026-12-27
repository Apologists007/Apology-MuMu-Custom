#pragma once

#include "atlas.h"
#include <algorithm>

namespace blood_gothic {

struct Rect { float x, y, w, h; };

template <typename Draw>
void quads(Sprite sprite, Rect target, Draw draw) {
    if (target.w <= 0 || target.h <= 0) return;
    const auto &art = slice(sprite);
    const int horizontal = art.left + art.right;
    const int vertical = art.top + art.bottom;
    const float xScale = (std::min)(target.w / (std::max)(1, horizontal),
        horizontal && !vertical ? (std::min)(.5f, target.h / art.height) : .5f);
    const float yScale = (std::min)(target.h / (std::max)(1, vertical),
        vertical && !horizontal ? (std::min)(.5f, target.w / art.width) : .5f);
    const int xs[] = {0, art.left, art.width - art.right, art.width};
    const int ys[] = {0, art.top, art.height - art.bottom, art.height};
    const float xd[] = {0, art.left * xScale, target.w - art.right * xScale, target.w};
    const float yd[] = {0, art.top * yScale, target.h - art.bottom * yScale, target.h};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            const float w = xd[col + 1] - xd[col], h = yd[row + 1] - yd[row];
            if (w > 0 && h > 0)
                draw(Rect{target.x + xd[col], target.y + yd[row], w, h},
                     Rect{float(xs[col]), float(ys[row]), float(xs[col + 1] - xs[col]), float(ys[row + 1] - ys[row])});
        }
}

template <typename Draw>
void windowFrame(Rect r, float maxCorner, Draw draw) {
    const float c = (std::min)({maxCorner, r.w / 3, r.h / 3});
    if (c <= 0) return;
    const float inset = c * .81f;
    const float rail = c / 4;
    const float right = r.x + r.w, bottom = r.y + r.h;
    draw(Sprite::window_edge_top, Rect{r.x + inset, r.y, r.w - 2 * inset, rail});
    draw(Sprite::window_edge_bottom, Rect{r.x + inset, bottom - rail, r.w - 2 * inset, rail});
    draw(Sprite::window_edge_left, Rect{r.x, r.y + inset, rail, r.h - 2 * inset});
    draw(Sprite::window_edge_right, Rect{right - rail, r.y + inset, rail, r.h - 2 * inset});
    draw(Sprite::window_corner_tl, Rect{r.x, r.y, c, c});
    draw(Sprite::window_corner_tr, Rect{right - c, r.y, c, c});
    draw(Sprite::window_corner_bl, Rect{r.x, bottom - c, c, c});
    draw(Sprite::window_corner_br, Rect{right - c, bottom - c, c, c});
}

} // namespace blood_gothic
