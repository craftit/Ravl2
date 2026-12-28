//
// Display: display:// URL control parsing, and commands applied to a channel registry (headless).
//

#include <cmath>
#include <limits>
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
#include "Ravl2/Display/SetVolume3D.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/SetPointCloud3D.hh"
#include "Ravl2/Display/SetLines3D.hh"
#include "Ravl2/Geometry/PolyLine.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/3D/VoxelGrid.hh"
#include "Ravl2/IO/Save.hh"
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

  namespace
  {
    //! The float image a channel shows, under any overlays.
    Image2DNode<float> *floatImage(ChannelRegistry &channels, const std::string &name)
    {
      return dynamic_cast<Image2DNode<float> *>(baseContentSlot(channels.getOrCreateChannel(name).sceneContent).get());
    }

    //! A volume whose value says where it is: 100 i + 10 j + k. Ranges not starting at 0.
    Array<float, 3> labelledVolume(const IndexRange<3> &range)
    {
      Array<float, 3> v(range);
      for(int i : range[0])
        for(int j : range[1])
          for(int k : range[2])
            v[i][j][k] = float(100 * i + 10 * j + k);
      return v;
    }
  }// namespace

  TEST_CASE("A volume is shown a slice at a time, in its own coordinates")
  {
    ChannelRegistry channels;
    const IndexRange<3> range({{-1, 1}, {2, 5}, {0, 4}});
    SetVolume3D("vol", labelledVolume(range)).apply(channels);
    auto *node = floatImage(channels, "vol");
    REQUIRE(node != nullptr);
    // The middle slice across axis 0 (i = 0): rows are j, columns k.
    CHECK(node->height == 4);
    CHECK(node->width == 5);
    CHECK(node->originRow == 2);
    CHECK(node->originCol == 0);
    CHECK(node->samplePixel(1, 2) == float(100 * 0 + 10 * 4 + 1));
    CHECK(node->queryPixelInfo(1, 2).coordinateText == "voxel: (0, 4, 1)");
    // Every slice is shown with the whole volume's range.
    CHECK(node->getNormalization().policy == NormalizationPolicy::Fixed);
    CHECK(node->getNormalization().minVal == -100.0f + 20.0f);
    CHECK(node->getNormalization().maxVal == 100.0f + 50.0f + 4.0f);

    // Across axis 2 at k = 3: rows i, columns j.
    SetVolumeSlice("vol", 2, 3).apply(channels);
    node = floatImage(channels, "vol");
    CHECK(node->height == 3);
    CHECK(node->width == 4);
    CHECK(node->originRow == -1);
    CHECK(node->originCol == 2);
    CHECK(node->samplePixel(3, 0) == float(100 * -1 + 10 * 5 + 3));
    CHECK(node->queryPixelInfo(3, 0).coordinateText == "voxel: (-1, 5, 3)");
    // Across axis 1, out of range: clamped to the last slice.
    SetVolumeSlice("vol", 1, 99).apply(channels);
    CHECK(channels.getOrCreateChannel("vol").volume->index == 5);
    node = floatImage(channels, "vol");
    CHECK(node->height == 3);// rows i, columns k
    CHECK(node->width == 5);
    CHECK(node->samplePixel(3, 2) == float(100 * 1 + 10 * 5 + 3));
    CHECK(node->queryPixelInfo(3, 2).coordinateText == "voxel: (1, 5, 3)");
    SetVolumeSlice("vol", 1, -99).apply(channels);
    CHECK(channels.getOrCreateChannel("vol").volume->index == 2);
    SetVolumeSlice("vol", 1, 5).apply(channels);

    // A new volume of the same size (one being built) keeps the slice; another size starts again.
    SetVolume3D("vol", labelledVolume(range)).apply(channels);
    CHECK(channels.getOrCreateChannel("vol").volume->axis == 1);
    CHECK(channels.getOrCreateChannel("vol").volume->index == 5);
    SetVolume3D("vol", labelledVolume(IndexRange<3>({{0, 3}, {0, 3}, {0, 3}}))).apply(channels);
    CHECK(channels.getOrCreateChannel("vol").volume->axis == 0);
    CHECK(channels.getOrCreateChannel("vol").volume->index == 1);

    // The channel's own normalization wins over the volume's range, and Auto goes back to it.
    NormalizationSettings fixed {};
    fixed.policy = NormalizationPolicy::Fixed;
    fixed.minVal = -1;
    fixed.maxVal = 2;
    SetNormalization2D("vol", fixed).apply(channels);
    CHECK(floatImage(channels, "vol")->getNormalization().maxVal == 2.0f);
    SetNormalization2D("vol", NormalizationSettings {}).apply(channels);
    CHECK(floatImage(channels, "vol")->getNormalization().policy == NormalizationPolicy::Fixed);
    CHECK(floatImage(channels, "vol")->getNormalization().maxVal == 333.0f);

    // A plain image replaces the volume, and reads as rows and columns again.
    SetBaseImage2D<float> image("vol");
    image.width = 2;
    image.height = 2;
    image.data.assign(4, 1.0f);
    image.apply(channels);
    CHECK_FALSE(channels.getOrCreateChannel("vol").volume.has_value());
    CHECK(floatImage(channels, "vol")->queryPixelInfo(0, 0).coordinateText == "row: 0, col: 0");
  }

  TEST_CASE("A volume's range leaves out NaN, which is shown as its own colour")
  {
    ChannelRegistry channels;
    const IndexRange<3> range({{0, 2}, {0, 2}, {0, 2}});
    Array<float, 3> v(range, std::numeric_limits<float>::quiet_NaN());
    v[1][1][1] = 2.0f;
    v[0][1][1] = -3.0f;
    v[2][2][2] = std::numeric_limits<float>::infinity();// not part of the range either
    SetVolume3D("vol", v).apply(channels);
    const auto &state = *channels.getOrCreateChannel("vol").volume;
    CHECK(state.minValue == -3.0f);
    CHECK(state.maxValue == 2.0f);
    CHECK(std::isnan(floatImage(channels, "vol")->samplePixel(0, 0)));
    // Nothing known: a range that can still be shown.
    SetVolume3D("empty", Array<float, 3>(range, std::numeric_limits<float>::quiet_NaN())).apply(channels);
    CHECK(channels.getOrCreateChannel("empty").volume->minValue < channels.getOrCreateChannel("empty").volume->maxValue);
    // What's drawn: NaN in its own colour (not a grey), infinities at the ends, values across the range.
    using Node = Image2DNode<float>;
    const auto nan = Node::displayColour(std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f);
    CHECK(nan[0] == Node::nanColour[0]);
    CHECK(nan[1] == Node::nanColour[1]);
    CHECK(nan[0] != nan[1]);
    CHECK(Node::displayColour(std::numeric_limits<float>::infinity(), 0.0f, 1.0f)[0] == 255);
    CHECK(Node::displayColour(-std::numeric_limits<float>::infinity(), 0.0f, 1.0f)[0] == 0);
    CHECK(Node::displayColour(0.5f, 0.0f, 1.0f)[1] == 128);
  }

  TEST_CASE("Volumes are taken by display:// URLs")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);// whatever other tests left
    const IndexRange<3> range({{0, 3}, {0, 3}, {0, 3}});
    CHECK(ioSave("display://volumeTest:Axis=2:Slice=1", labelledVolume(range)));
    const VoxelFrame frame;
    CHECK(ioSave("display://voxelTest", VoxelVolume<float>(frame, range, 1.0f)));
    ChannelRegistry channels;
    CHECK(applyQueuedForTests(channels) == 2);
    const auto &volume = channels.getOrCreateChannel("volumeTest").volume;
    REQUIRE(volume.has_value());
    CHECK(volume->axis == 2);
    CHECK(volume->index == 1);
    CHECK(volume->voxels[1][2][3] == 123.0f);
    REQUIRE(channels.getOrCreateChannel("voxelTest").volume.has_value());
    CHECK(channels.getOrCreateChannel("voxelTest").volume->axis == 0);
  }

  namespace
  {
    //! Where a point lands in the camera's clip space, divided out: x and y in [-1, 1] and z in [0, 1] when seen.
    Eigen::Vector3f toNdc(const OrbitCamera &camera, const Eigen::Vector3f &p)
    {
      const Eigen::Vector4f clip = camera.buildProjMatrix() * camera.buildViewMatrix() * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
      return clip.head<3>() / clip.w();
    }
  
  TEST_CASE("Textured meshes reach a 3D view with their images and mip levels")
  {
    // A 3 x 5 image whose range doesn't start at 0, as a texture: levels 5 x 3, 2 x 1 and 1 x 1, RGBA.
    Array<PixelRGB8, 2> image(IndexRange<2>({{10, 12}, {-2, 2}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image[r][c] = PixelRGB8(uint8_t(10 * (r - 10)), uint8_t(c + 2), 200);
    const ItemTexture texture = makeItemTexture(image);
    CHECK(texture.width == 5);
    CHECK(texture.height == 3);
    CHECK(texture.levels == 3);
    REQUIRE(texture.rgba);
    CHECK(texture.rgba->size() == size_t(5 * 3 + 2 * 1 + 1) * 4);
    const auto &bytes = *texture.rgba;
    CHECK(bytes[0] == 0);// row 10, col -2
    CHECK(bytes[1] == 0);
    CHECK(bytes[3] == 255);
    CHECK(bytes[(5 * 2 + 4) * 4 + 0] == 20);// row 12, col 2
    CHECK(bytes[(5 * 2 + 4) * 4 + 1] == 4);
    // Level 1, pixel 0: the mean of rows 0-1, cols 0-1 of level 0: red (0 + 0 + 10 + 10) / 4, green (0 + 1 + 0 + 1) / 4.
    CHECK(bytes[15 * 4 + 0] == 5);
    CHECK(bytes[15 * 4 + 1] == 1);// (2 + 2) / 4
    CHECK(bytes[15 * 4 + 2] == 200);

    // A mesh with two textures: faces on texture 1, 0, 1, and one on a texture it hasn't got.
    std::vector<Vertex<float>> vertices;
    for(int i = 0; i < 4; ++i)
      vertices.emplace_back(toPoint<float>(float(i), 0, 0));
    const auto rc = [](float r, float c) { return toPoint<float>(r, c); };
    std::vector<Tri<float>> faces {Tri<float>(0, 1, 2, rc(0.1f, 0.2f), rc(0.3f, 0.4f), rc(0.5f, 0.6f), 1),
                                   Tri<float>(1, 2, 3, rc(0, 0), rc(0, 1), rc(1, 1), 0),
                                   Tri<float>(0, 2, 3, rc(0, 0), rc(1, 0), rc(1, 1), 1),
                                   Tri<float>(0, 1, 3, rc(0, 0), rc(1, 0), rc(1, 1), 7)};
    TexTriMesh<float> mesh(vertices, faces, std::vector<Array<PixelRGB8, 2>> {image, image});
    const Scene3DItem item = texMeshItem(mesh);
    REQUIRE(item.textured());
    CHECK(item.positions.size() == 9);
    CHECK(item.textureFaces == std::vector<uint32_t> {0, 1, 3});// texture 0's one face, then texture 1's two
    CHECK(item.textures.size() == 2);
    CHECK(item.leftOut == 1);
    // Texture 1's first face is the mesh's first: (row, col) given, (u, v) = (col, row) taken.
    CHECK(item.positions[3].x() == 0.0f);
    CHECK(item.texcoords[3].x() == 0.2f);
    CHECK(item.texcoords[3].y() == 0.1f);

    // Through display://, as any mesh.
    setHeadless(true);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    REQUIRE(ioSave("display://texmesh:Name=room", mesh));
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    auto *view = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("texmesh").sceneContent.get());
    REQUIRE(view != nullptr);
    REQUIRE(view->items().contains("room"));
    CHECK(view->items().at("room").textured());
    CHECK(view->items().at("room").textures.size() == 2);
    // Without textures, a plain lit mesh.
    SetMesh3D plain("texmesh", TexTriMesh<float>(TriMesh<float>(vertices, {Tri<float>(0, 1, 2)})));
    CHECK(plain.textured == nullptr);
    CHECK(plain.mesh.faces().size() == 1);
  }
}// namespace

  TEST_CASE("A mesh shown in 3D gets vertex normals and the camera fits it")
  {
    ChannelRegistry channels;
    // A cube with no normals, away from the origin and not of unit size, and a face that refers to no vertex.
    TriMesh<float> cube = createTriMeshCube(40.0f, toPoint<float>(100, -20, 300));
    for(auto &v : cube.vertices())
      v.normal() = Vector<float, 3>::Zero();
    cube.faces().emplace_back(0u, 1u, 999u);
    SetVolume3D("view", Array<float, 3>(IndexRange<3>({{0, 1}, {0, 1}, {0, 1}}), 0.0f)).apply(channels);
    SetMesh3D cmd("view", cube);
    cmd.colour = 0xff0000ffu;
    cmd.apply(channels);

    auto &ch = channels.getOrCreateChannel("view");
    CHECK(ch.viewMode == ViewMode::View3D);
    CHECK_FALSE(ch.volume.has_value());// a 3D view replaces a volume's slices
    auto *vp = dynamic_cast<Viewport3DNode *>(ch.sceneContent.get());
    REQUIRE(vp != nullptr);
    REQUIRE(vp->items().size() == 1);
    const Scene3DItem &item = vp->items().at("mesh");
    CHECK(item.colour == 0xff0000ffu);
    CHECK(item.indices.size() == (cube.faces().size() - 1) * 3);// the bad face left out
    REQUIRE(item.normals.size() == item.positions.size());
    for(const auto &n : item.normals)
      CHECK(std::abs(n.norm() - 1.0f) < 1e-4f);

    // The first item fits the camera: every corner of the box in view, and the box not lost in the middle.
    vp->setDepthRange();
    const auto box = vp->bounds();
    REQUIRE(box.has_value());
    float widest = 0;
    for(int corner = 0; corner < 8; ++corner) {
      const Eigen::Vector3f p((corner & 1) ? box->max(0) : box->min(0), (corner & 2) ? box->max(1) : box->min(1), (corner & 4) ? box->max(2) : box->min(2));
      const Eigen::Vector3f ndc = toNdc(vp->camera, p);
      CHECK(std::abs(ndc.x()) <= 1.0f);
      CHECK(std::abs(ndc.y()) <= 1.0f);
      CHECK(ndc.z() > 0.0f);
      CHECK(ndc.z() < 1.0f);
      widest = std::max({widest, std::abs(ndc.x()), std::abs(ndc.y())});
    }
    CHECK(widest > 0.4f);
    CHECK(vp->gridCellSize == 10.0f);// a power of ten, tens of cells across the cube

    // Another mesh under another name adds to the view without moving the camera; the same name replaces.
    const Eigen::Vector3f target = vp->camera.target;
    SetMesh3D("view", createTriMeshCube(1.0f)).apply(channels);
    SetMesh3D second("view", createTriMeshSphere(4, 8, 2.0f));
    second.name = "ball";
    second.apply(channels);
    CHECK(vp->items().size() == 2);
    CHECK(vp->items().at("mesh").positions.size() == createTriMeshCube(1.0f).vertices().size());
    CHECK(vp->camera.target == target);
    FitView3D("view").apply(channels);
    CHECK((vp->camera.target - box->center()).norm() > 1.0f);// now around both
  }

  TEST_CASE("Point clouds are an item of a 3D view")
  {
    ChannelRegistry channels;
    SetPointCloud3D points("cloud");
    points.positions = {Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(1, 2, 3)};
    points.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("cloud").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->items().at("points").kind == Scene3DItem::Kind::Points);
    CHECK(vp->items().at("points").positions.size() == 2);
    CHECK(vp->lastPointCount == 2u);
    CHECK(vp->bounds()->max(2) == 3.0f);
  }

  TEST_CASE("Several named point clouds share a 3D view")
  {
    ChannelRegistry channels;
    SetPointCloud3D first("clouds");
    first.positions = {Eigen::Vector3f(0, 0, 0)};
    first.apply(channels);
    SetPointCloud3D second("clouds");
    second.name = "piece2";
    second.colour = 0xff00ff00u;
    second.positions = {Eigen::Vector3f(1, 0, 0), Eigen::Vector3f(2, 0, 0)};
    second.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("clouds").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->items().size() == 2);
    CHECK(vp->items().at("points").colour == 0xffffffffu);
    CHECK(vp->items().at("piece2").colour == 0xff00ff00u);
    CHECK(vp->items().at("piece2").positions.size() == 2);
  }

  TEST_CASE("Lines in a 3D view: a path, a closed path, and given segments")
  {
    ChannelRegistry channels;
    SetLines3D path("lines");
    path.positions = {Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(1, 0, 0), Eigen::Vector3f(1, 1, 0)};
    path.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("lines").sceneContent.get());
    REQUIRE(vp != nullptr);
    const Scene3DItem &open = vp->items().at("lines");
    CHECK(open.kind == Scene3DItem::Kind::Lines);
    CHECK(open.indices == std::vector<uint32_t> {0, 1, 1, 2});
    CHECK(open.colour == 0xffffffffu);

    path.closed = true;
    path.apply(channels);
    CHECK(vp->items().at("lines").indices == std::vector<uint32_t> {0, 1, 1, 2, 2, 0});

    // Given pairs; one refers to a position there isn't, and is left out.
    SetLines3D segments("lines");
    segments.name = "outline";
    segments.colour = 0xff0000ffu;
    segments.addSegment(Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(0, 0, 1));
    segments.indices.insert(segments.indices.end(), {1u, 7u});
    segments.apply(channels);
    CHECK(vp->items().size() == 2);
    CHECK(vp->items().at("outline").indices == std::vector<uint32_t> {0, 1});
    CHECK(vp->items().at("outline").colour == 0xff0000ffu);
  }

  TEST_CASE("A fit can leave out stray points, or fit a given box")
  {
    // A cloud filling the unit cube, and two strays far away.
    ChannelRegistry channels;
    SetPointCloud3D cloud("fit");
    for(int i = 0; i < 1000; ++i)
      cloud.positions.emplace_back(float(i % 10) / 9.0f, float((i / 10) % 10) / 9.0f, float(i / 100) / 9.0f);
    cloud.positions.emplace_back(1e4f, -1e4f, 1e4f);
    cloud.positions.emplace_back(-1e4f, 1e4f, -1e4f);
    cloud.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("fit").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->camera.distance > 1e4f);// all of it, by default

    const auto middle = vp->bounds(0.98f);
    REQUIRE(middle.has_value());
    for(unsigned i = 0; i < 3; ++i) {
      CHECK(middle->min(i) == 0.0f);
      CHECK(middle->max(i) == 1.0f);
    }
    CHECK(vp->bounds(1.0f)->max(0) == 1e4f);

    FitView3D keep("fit");
    keep.keep = 0.98f;
    keep.apply(channels);
    CHECK((vp->camera.target - Eigen::Vector3f(0.5f, 0.5f, 0.5f)).norm() < 1e-5f);
    CHECK(vp->camera.distance < 3.0f);
    CHECK(vp->fitKeep == 0.98f);
    vp->camera.target = Eigen::Vector3f(5, 5, 5);
    FitView3D("fit").apply(channels);// keeps the view's fitKeep
    CHECK((vp->camera.target - Eigen::Vector3f(0.5f, 0.5f, 0.5f)).norm() < 1e-5f);

    FitView3D box("fit");
    box.box = Range<float, 3>(toPoint<float>(10, 10, 10), toPoint<float>(12, 12, 12));
    box.apply(channels);
    CHECK((vp->camera.target - Eigen::Vector3f(11, 11, 11)).norm() < 1e-5f);
  }

  TEST_CASE("Points and lines are taken by display:// URLs, with names, colours and a fit")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    PointSet<float, 3> cloud({toPoint<float>(0, 0, 0), toPoint<float>(1, 1, 1), toPoint<float>(1000, 0, 0)});
    CHECK(ioSave("display://urlScene:Name=piece:Color=#00ff00ff", cloud));
    PolyLine<float, 3> path(std::vector<Point<float, 3>> {toPoint<float>(0, 0, 0), toPoint<float>(1, 0, 0), toPoint<float>(1, 1, 0)});
    CHECK(ioSave("display://urlScene:Name=path:Color=#ff0000ff:Closed=1:Fit=0.5", path));
    ChannelRegistry channels;
    CHECK(applyQueuedForTests(channels) == 3);// the points, the lines and the fit
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("urlScene").sceneContent.get());
    REQUIRE(vp != nullptr);
    REQUIRE(vp->items().contains("piece"));
    CHECK(vp->items().at("piece").colour == 0xff00ff00u);
    REQUIRE(vp->items().contains("path"));
    CHECK(vp->items().at("path").kind == Scene3DItem::Kind::Lines);
    CHECK(vp->items().at("path").indices.size() == 6);
    CHECK(vp->items().at("path").colour == 0xff0000ffu);
    CHECK(vp->fitKeep == 0.5f);
    CHECK(vp->camera.distance < 10.0f);// the point at 1000 left out
  }

  TEST_CASE("3D items can be hidden by name, and hidden items aren't fitted")
  {
    ChannelRegistry channels;
    SetView3D early("hide");
    early.hide = {"later"};// a name with no item yet
    early.apply(channels);
    SetPointCloud3D near("hide");
    near.positions = {Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(1, 1, 1)};
    near.apply(channels);
    SetPointCloud3D far("hide");
    far.name = "later";
    far.positions = {Eigen::Vector3f(500, 0, 0)};
    far.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("hide").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK_FALSE(vp->visible("later"));
    CHECK(vp->visible("points"));
    CHECK(vp->bounds()->max(0) == 1.0f);
    far.apply(channels);// replaced, still hidden
    CHECK_FALSE(vp->visible("later"));

    SetView3D show("hide");
    show.show = {"later"};
    show.hide = {"points"};
    show.apply(channels);
    CHECK(vp->visible("later"));
    CHECK(vp->bounds()->min(0) == 500.0f);
    FitView3D("hide").apply(channels);
    CHECK((vp->camera.target - Eigen::Vector3f(500, 0, 0)).norm() < 1e-3f);
  }

  TEST_CASE("A 3D view's up axis turns the world so that axis is drawn up")
  {
    CHECK(parseUpAxis("+z") == UpAxis::PlusZ);
    CHECK(parseUpAxis("Z") == UpAxis::PlusZ);
    CHECK(parseUpAxis("-Y") == UpAxis::MinusY);
    CHECK_FALSE(parseUpAxis("up").has_value());
    const std::pair<UpAxis, Eigen::Vector3f> cases[] = {{UpAxis::PlusY, Eigen::Vector3f::UnitY()}, {UpAxis::MinusY, -Eigen::Vector3f::UnitY()}, {UpAxis::PlusZ, Eigen::Vector3f::UnitZ()}, {UpAxis::MinusZ, -Eigen::Vector3f::UnitZ()}};
    for(const auto &[up, axis] : cases) {
      const Eigen::Matrix3f r = upRotation(up);
      CHECK(std::abs(r.determinant() - 1.0f) < 1e-6f);// a turn, not a mirror
      CHECK((r * axis - Eigen::Vector3f::UnitY()).norm() < 1e-6f);
      CHECK((r * Eigen::Vector3f::UnitX() - Eigen::Vector3f::UnitX()).norm() < 1e-6f);
      CHECK(parseUpAxis(toString(up)) == up);
    }

    // A point cloud standing on z = 0, up z: fitted in the view's coordinates, and every point in view.
    ChannelRegistry channels;
    SetView3D zUp("up");
    zUp.up = UpAxis::PlusZ;
    zUp.apply(channels);
    SetPointCloud3D cloud("up");
    for(int i = 0; i < 8; ++i)
      cloud.positions.emplace_back(float(i & 1) * 4.0f, float((i >> 1) & 1) * 2.0f, float(i >> 2) * 10.0f);
    cloud.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("up").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->up() == UpAxis::PlusZ);
    CHECK((vp->camera.target - Eigen::Vector3f(2, 5, -1)).norm() < 1e-5f);// world (2, 1, 5)
    vp->setDepthRange();
    for(const auto &p : cloud.positions) {
      const Eigen::Vector3f ndc = toNdc(vp->camera, upRotation(UpAxis::PlusZ) * p);
      CHECK(std::abs(ndc.x()) <= 1.0f);
      CHECK(std::abs(ndc.y()) <= 1.0f);
      CHECK(ndc.z() > 0.0f);
      CHECK(ndc.z() < 1.0f);
    }
    // The tallest points are drawn above the lowest (screen y up in NDC).
    CHECK(toNdc(vp->camera, upRotation(UpAxis::PlusZ) * Eigen::Vector3f(0, 0, 10)).y() > toNdc(vp->camera, upRotation(UpAxis::PlusZ) * Eigen::Vector3f(0, 0, 0)).y());
    // Changing the way up keeps the camera on the same world point.
    vp->setUp(UpAxis::MinusY);
    CHECK((upRotation(UpAxis::MinusY).transpose() * vp->camera.target - Eigen::Vector3f(2, 1, 5)).norm() < 1e-5f);
  }

  TEST_CASE("The way up and hidden items are taken by display:// URLs")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    PointSet<float, 3> cloud({toPoint<float>(0, 0, 0), toPoint<float>(1, 1, 1)});
    CHECK(ioSave("display://upScene:Up=+Z:Hide=path,other", cloud));
    ChannelRegistry channels;
    CHECK(applyQueuedForTests(channels) == 2);// the view's settings, then the points
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("upScene").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->up() == UpAxis::PlusZ);
    CHECK_FALSE(vp->visible("path"));
    CHECK_FALSE(vp->visible("other"));
    CHECK(vp->visible("points"));
  }

  TEST_CASE("Points can be drawn bigger than a pixel")
  {
    ChannelRegistry channels;
    SetPointCloud3D cloud("big");
    cloud.positions = {Eigen::Vector3f(0, 0, 0)};
    cloud.pointSize = 4.0f;
    cloud.apply(channels);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("big").sceneContent.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->items().at("points").pointSize == 4.0f);
    CHECK(vp->setPointSize("points", 200.0f));
    CHECK(vp->items().at("points").pointSize == 64.0f);// clamped
    CHECK(vp->setPointSize("points", std::numeric_limits<float>::quiet_NaN()));
    CHECK(vp->items().at("points").pointSize == 1.0f);
    CHECK_FALSE(vp->setPointSize("none", 3.0f));
    SetLines3D lines("big");
    lines.addSegment(Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(1, 0, 0));
    lines.apply(channels);
    CHECK_FALSE(vp->setPointSize("lines", 3.0f));// not points

    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    CHECK(ioSave("display://bigUrl:PointSize=3", PointSet<float, 3>({toPoint<float>(0, 0, 0)})));
    ChannelRegistry fromUrl;
    CHECK(applyQueuedForTests(fromUrl) == 1);
    auto *vpUrl = dynamic_cast<Viewport3DNode *>(fromUrl.getOrCreateChannel("bigUrl").sceneContent.get());
    REQUIRE(vpUrl != nullptr);
    CHECK(vpUrl->items().at("points").pointSize == 3.0f);
  }

  TEST_CASE("Meshes are taken by display:// URLs")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    CHECK(ioSave("display://meshTest:Name=box:Color=#ff8000ff", createTriMeshCube(1.0f)));
    ChannelRegistry channels;
    CHECK(applyQueuedForTests(channels) == 1);
    auto *vp = dynamic_cast<Viewport3DNode *>(channels.getOrCreateChannel("meshTest").sceneContent.get());
    REQUIRE(vp != nullptr);
    REQUIRE(vp->items().contains("box"));
    CHECK(vp->items().at("box").colour == 0xff0080ffu);// IM_COL32: alpha, blue, green, red
  }

  TEST_CASE("An image or an overlay sent to a channel showing 3D")
  {
    ChannelRegistry channels;
    SetMesh3D("scene", createTriMeshCube(1.0f)).apply(channels);
    auto &ch = channels.getOrCreateChannel("scene");
    // An overlay has no image to go on: the 3D view stays.
    AddPolylineOverlay2D overlay(PolyLine<float, 2>({toPoint<float>(0, 0), toPoint<float>(1, 1)}));
    overlay.channel = "scene";
    overlay.apply(channels);
    CHECK(ch.viewMode == ViewMode::View3D);
    REQUIRE(dynamic_cast<Viewport3DNode *>(ch.sceneContent.get()) != nullptr);
    // An image replaces the view, and the channel shows it in 2D.
    SetBaseImage2D<float> image("scene");
    image.width = 2;
    image.height = 2;
    image.data.assign(4, 1.0f);
    image.apply(channels);
    CHECK(ch.viewMode == ViewMode::View2D);
    CHECK(dynamic_cast<Image2DNode<float> *>(ch.sceneContent.get()) != nullptr);
    // And a mesh after that makes a 3D view again.
    SetMesh3D("scene", createTriMeshCube(1.0f)).apply(channels);
    CHECK(ch.viewMode == ViewMode::View3D);
    CHECK(dynamic_cast<Viewport3DNode *>(ch.sceneContent.get()) != nullptr);
  }

  TEST_CASE("3D views give their bgfx view back")
  {
    ViewIdPool pool;
    std::vector<uint16_t> taken;
    while(auto id = pool.acquire())
      taken.push_back(*id);
    CHECK(taken.size() == size_t(ViewIdPool::end - ViewIdPool::first));
    CHECK(taken.front() == ViewIdPool::first);
    CHECK_FALSE(pool.acquire().has_value());
    pool.release(taken[7]);
    CHECK(pool.acquire() == taken[7]);
    CHECK_FALSE(pool.acquire().has_value());
  }

  TEST_CASE("Points that aren't finite, or one point, don't break the 3D camera")
  {
    Viewport3DNode vp;
    Scene3DItem item;
    item.kind = Scene3DItem::Kind::Points;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    item.positions = {Eigen::Vector3f(nan, 0, 0), Eigen::Vector3f(1, 2, 3), Eigen::Vector3f(inf, 0, 0), Eigen::Vector3f(2, 2, 3)};
    vp.setItem("points", item);
    REQUIRE(vp.bounds().has_value());
    CHECK(vp.bounds()->min(0) == 1.0f);
    CHECK(vp.bounds()->max(0) == 2.0f);
    CHECK(vp.camera.target.allFinite());
    CHECK(std::isfinite(vp.camera.distance));

    // One point, far from the origin and at it: a camera that can still be told from its target, and a grid.
    for(const Eigen::Vector3f &at : {Eigen::Vector3f(100, 100, 100), Eigen::Vector3f(0, 0, 0)}) {
      Viewport3DNode single;
      Scene3DItem one;
      one.kind = Scene3DItem::Kind::Points;
      one.positions = {at};
      single.setItem("one", one);
      single.setDepthRange();
      const Eigen::Vector3f eye = single.camera.target + single.camera.distance * Eigen::Vector3f::UnitZ();
      CHECK((eye - single.camera.target).norm() > 1e-4f * std::max(1.0f, at.norm()));
      CHECK(single.camera.nearZ < single.camera.distance);
      CHECK(single.camera.nearZ > 0.0f);
      CHECK(single.gridHalfCells >= 1);
      CHECK(single.gridHalfCells <= 200);
      CHECK(toNdc(single.camera, at).allFinite());
    }
  }
}
