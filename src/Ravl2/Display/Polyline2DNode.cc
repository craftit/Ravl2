#include "Ravl2/Display/Polyline2DNode.hh"
#include "Ravl2/Display/RenderContext.hh"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#pragma GCC diagnostic pop

namespace Ravl2::DebugDisplay
{

  SDL_FPoint imageToScreen(const SDL_FPoint &origin, const Ravl2::ScaleTranslate<float, 2> &view, const SDL_FPoint &at,
                           const SDL_FPoint &firstPixel) noexcept
  {
    const auto &scale = view.scaleVector();
    const auto &offset = view.translation();
    return SDL_FPoint {origin.x + offset[0] + (at.x - firstPixel.x + 0.5f) * scale[0],
                       origin.y + offset[1] + (at.y - firstPixel.y + 0.5f) * scale[1]};
  }

  void Polyline2DNode::render(RenderContext &ctx)
  {
    ImDrawList *drawList = ctx.imguiDrawList;
    if(!drawList) return;

    const size_t n = m_vertices.size();
    if(n < 2) return;
    auto toScreen = [&ctx](const SDL_FPoint &at) {
      const SDL_FPoint p = imageToScreen(ctx.origin, ctx.view2D, at, ctx.firstPixel);
      return ImVec2(p.x, p.y);
    };

    // Draw line segments
    for(size_t i = 1; i < n; ++i) {
      const auto &a = m_vertices[i - 1];
      const auto &b = m_vertices[i];
      ImVec2 sa = toScreen(a);
      ImVec2 sb = toScreen(b);
      drawList->AddLine(sa, sb, m_rgba, m_thickness);
    }

    // Draw closing segment if closed
    if(m_closed && n >= 3) {
      const auto &a = m_vertices.back();
      const auto &b = m_vertices.front();
      ImVec2 sa = toScreen(a);
      ImVec2 sb = toScreen(b);
      drawList->AddLine(sa, sb, m_rgba, m_thickness);
    }
  }

}// namespace Ravl2::DebugDisplay
