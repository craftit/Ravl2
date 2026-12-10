//
// Display: display:// URL control parsing, and commands applied to a channel registry (headless).
//

#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/Display/AddPolylineOverlay2D.hh"
#include "Ravl2/Display/AddSeriesData.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/CompositeNode.hh"
#include "Ravl2/Display/Image2DNode.hh"
#include "Ravl2/Display/Polyline2DNode.hh"
#include "Ravl2/Display/SetBaseImage2D.hh"
#include "Ravl2/Display/SetNormalization2D.hh"
#include "Ravl2/Display/UrlControls.hh"

namespace Ravl2::DebugDisplay
{
  TEST_CASE("Display URL flags match whole tokens")
  {
    using namespace UrlControls;
    CHECK(hasFlag(":Clear", ":Clear"));
    CHECK(hasFlag(":Norm=Auto:clear", ":Clear"));
    // ":Clear" used to match these and wipe the whole channel.
    CHECK_FALSE(hasFlag(":ClearOverlays", ":Clear"));
    CHECK_FALSE(hasFlag(":ClearPlot:Mode=Replace", ":Clear"));
    CHECK(hasFlag(":ClearPlot:Mode=Replace", ":ClearPlot"));
  }

  TEST_CASE("Display URL values are matched by key, case-insensitively")
  {
    using namespace UrlControls;
    CHECK(value(":mode=replace:Series=a", ":Mode=") == std::optional<std::string>("replace"));
    CHECK(iequals(*value(":Mode=ringbuffer", "Mode"), "RingBuffer"));
    CHECK_FALSE(value(":Modes=x", ":Mode=").has_value());
  }

  TEST_CASE("Display URL normalization controls")
  {
    using namespace UrlControls;
    auto pct = parseNormalization(":Norm=Pct:5,95");
    REQUIRE(pct.has_value());
    CHECK(pct->policy == NormalizationPolicy::Percentile);
    CHECK(pct->lowPct == 5.0f);// used to fall back to the default 1
    CHECK(pct->highPct == 95.0f);

    auto pct2 = parseNormalization(":Clear:Normalize=Percentile=2,98:Mode=Append");
    REQUIRE(pct2.has_value());
    CHECK(pct2->lowPct == 2.0f);

    auto fixed = parseNormalization(":norm=fixed=0,255");
    REQUIRE(fixed.has_value());
    CHECK(fixed->policy == NormalizationPolicy::Fixed);
    CHECK(fixed->maxVal == 255.0f);

    auto autoNorm = parseNormalization(":Norm=Auto");
    REQUIRE(autoNorm.has_value());
    CHECK(autoNorm->policy == NormalizationPolicy::Auto);
    CHECK_FALSE(parseNormalization(":Mode=Replace").has_value());
  }

  TEST_CASE("Image updates and normalization reach an image under overlays")
  {
    ChannelRegistry channels;
    auto setImage = [&](float value) {
      SetBaseImage2D<float> cmd("img");
      cmd.width = 2;
      cmd.height = 2;
      cmd.data.assign(4, value);
      cmd.apply(channels);
    };
    setImage(1.0f);

    AddPolylineOverlay2D overlay(PolyLine<float, 2>({toPoint<float>(0, 0), toPoint<float>(1, 1)}));
    overlay.channel = "img";
    overlay.apply(channels);

    NormalizationSettings fixed {};
    fixed.policy = NormalizationPolicy::Fixed;
    fixed.minVal = 0.0f;
    fixed.maxVal = 10.0f;
    SetNormalization2D norm("img", fixed);
    norm.apply(channels);

    // A new image must not drop the overlay, and must keep the channel's normalization.
    setImage(2.0f);

    auto &ch = channels.getOrCreateChannel("img");
    auto *composite = dynamic_cast<CompositeNode *>(ch.sceneContent.get());
    REQUIRE(composite != nullptr);
    CHECK(composite->childCount() == 2);
    auto *image = dynamic_cast<Image2DNode<float> *>(baseContentSlot(ch.sceneContent).get());
    REQUIRE(image != nullptr);
    CHECK(image->getNormalization().policy == NormalizationPolicy::Fixed);
    CHECK(image->getData()[0] == 2.0f);
    CHECK(image->sample(0, 0).second == 0.2f);// 2 on a fixed [0,10] scale
  }

  TEST_CASE("Polyline overlay points are (row, col)")
  {
    ChannelRegistry channels;
    AddPolylineOverlay2D overlay(PolyLine<float, 2>({toPoint<float>(2, 7), toPoint<float>(3, 9)}));
    overlay.channel = "pts";
    overlay.apply(channels);
    auto *node = dynamic_cast<Polyline2DNode *>(channels.getOrCreateChannel("pts").sceneContent.get());
    REQUIRE(node != nullptr);
    REQUIRE(node->vertices().size() == 2);
    CHECK(node->vertices()[0].x == 7.0f);// column
    CHECK(node->vertices()[0].y == 2.0f);// row
  }
  TEST_CASE("Overlay points are drawn at pixel centres")
  {
    // At 10 screen pixels per image pixel, with the image's corner at (105, 207), pixel (x, y) = (3, 2) covers
    // [135, 145) x [227, 237).
    const ScaleTranslate<float, 2> view(toVector<float>(10, 10), toVector<float>(5, 7));
    const SDL_FPoint at = imageToScreen(SDL_FPoint {100, 200}, view, SDL_FPoint {3, 2});
    CHECK(at.x == 140.0f);
    CHECK(at.y == 232.0f);
    const SDL_FPoint corner = imageToScreen(SDL_FPoint {100, 200}, view, SDL_FPoint {-0.5f, -0.5f});
    CHECK(corner.x == 105.0f);
    CHECK(corner.y == 207.0f);
  }

  TEST_CASE("Images not starting at 0 keep their coordinates")
  {
    // An image from (10, -4): rows 10..12, columns -4..-1.
    Array<int16_t, 2> img(IndexRange<2>({{10, 12}, {-4, -1}}));
    for(int r : img.range(0))
      for(int c : img.range(1))
        img[r][c] = int16_t(r * 100 + c);
    ChannelRegistry channels;
    auto cmd = makeSetBaseImage2D(img);
    cmd->channel = "img";
    cmd->apply(channels);
    auto *node = dynamic_cast<Image2DNode<int16_t> *>(channels.getOrCreateChannel("img").sceneContent.get());
    REQUIRE(node != nullptr);
    CHECK(node->getWidth() == 4);
    CHECK(node->getHeight() == 3);
    CHECK(node->samplePixel(0, 0) == 10 * 100 - 4);// The first pixel, not (0, 0)
    CHECK(node->samplePixel(3, 2) == 12 * 100 - 1);
    // The readout gives the image's own coordinates.
    const auto query = node->queryPixelInfo(1, 2);
    REQUIRE(query.valid);
    CHECK(query.coordinateText == "row: 12, col: -3");

    // An overlay point on pixel (row 11, col -2) is drawn on that pixel: the image's second row, third column.
    const ScaleTranslate<float, 2> view(toVector<float>(10, 10), toVector<float>(5, 7));
    const SDL_FPoint firstPixel {float(node->originCol), float(node->originRow)};
    const SDL_FPoint at = imageToScreen(SDL_FPoint {100, 200}, view, SDL_FPoint {-2, 11}, firstPixel);
    CHECK(at.x == 100 + 5 + 2.5f * 10);
    CHECK(at.y == 200 + 7 + 1.5f * 10);
  }

  TEST_CASE("Display commands are dropped once the window is closed")
  {
    DebugDisplay::setHeadlessForTests(true);
    CHECK_FALSE(DebugDisplay::windowClosed());
    auto cmd = makeSetBaseImage2D(Array<uint8_t, 2>({2, 2}, uint8_t(1)));
    cmd->channel = "closed";
    CHECK(DebugDisplay::enqueue(cmd).has_value());
    DebugDisplay::setWindowClosedForTests(true);
    CHECK(DebugDisplay::windowClosed());
    CHECK_FALSE(DebugDisplay::enqueue(cmd).has_value());
    DebugDisplay::setWindowClosedForTests(false);
  }

  TEST_CASE("Appended plot series are capped")
  {
    ChannelRegistry channels;
    auto append = [&channels](int count) {
      auto cmd = std::make_shared<AddSeriesData>("plot", "s");
      cmd->y.assign(std::size_t(count), 1.0f);
      cmd->apply(channels);
    };
    append(10);
    auto &plot = *channels.getOrCreateChannel("plot").plotState;
    plot.maxAppendPoints = 25;
    append(10);
    append(10);
    // 30 points, capped at 25: the oldest go, the x values keep counting.
    REQUIRE(plot.series.at("s").y.size() == 25);
    CHECK(plot.series.at("s").x.back() == 29.0f);
    CHECK(plot.series.at("s").x.front() == 5.0f);
  }
}
