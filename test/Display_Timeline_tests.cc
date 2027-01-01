// The display's timeline: its state (rows, range, stepping, playing, readout) and the calls that send to it.
#include <mutex>
#include <thread>
#include <chrono>
#include <algorithm>
#include <any>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/Timeline.hh"
#include "Ravl2/Display/TimelineState.hh"
#include "Ravl2/Display/Timed3D.hh"
#include "Ravl2/Display/ImageSequence.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/CameraView3D.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    TimelineRow valuesRow(const std::string &name, std::vector<double> times, std::vector<double> values)
    {
      TimelineRow row;
      row.name = name;
      row.times = std::move(times);
      row.values = std::move(values);
      return row;
    }
  }// namespace

  TEST_CASE("A timeline's rows, range, steps and readout")
  {
    TimelineState tl;
    CHECK(tl.range() == std::pair(0.0, 1.0));// nothing yet

    // Samples given out of order are sorted, values kept with their times.
    TimelineRow speed = valuesRow("speed", {2.0, 0.0, 1.0, 3.0}, {0.2, 0.0, 2.5, 0.3});
    speed.max = 1.5;
    tl.setRow(speed);
    REQUIRE(tl.rows().size() == 1);
    CHECK(tl.rows()[0].times == std::vector<double> {0, 1, 2, 3});
    CHECK(tl.rows()[0].values == std::vector<double> {0.0, 2.5, 0.2, 0.3});

    TimelineRow pieces;
    pieces.name = "piece";
    pieces.kind = TimelineRow::Kind::Spans;
    pieces.times = {0.5, 2.5};
    pieces.ends = {1.5, 4.0};
    pieces.labels = {"a", "b"};
    tl.setRow(pieces);
    TimelineRow loops;
    loops.name = "loop";
    loops.kind = TimelineRow::Kind::Events;
    loops.times = {1.25};
    loops.labels = {"closed"};
    tl.setRow(loops);
    CHECK(tl.range() == std::pair(0.0, 4.0));// span ends count

    // Steps go to each value's and event's time, not the spans'.
    CHECK(tl.stepTimes() == std::vector<double> {0, 1, 1.25, 2, 3});
    CHECK(tl.step(1));
    CHECK(tl.time() == 1.0);
    CHECK(tl.step(1));
    CHECK(tl.time() == 1.25);
    CHECK(tl.step(-1));
    CHECK(tl.time() == 1.0);
    tl.setTime(3.0);
    CHECK_FALSE(tl.step(1));// no later step time

    // The readout at 1.1: the nearest value (2.5, over the limit), the span holding it, the last event before it.
    tl.setTime(1.1);
    auto readout = tl.readout();
    REQUIRE(readout.size() == 3);
    CHECK(readout[0].text == "2.5");
    CHECK(readout[0].outside);
    CHECK(readout[1].text == "a");
    CHECK(readout[2].text.empty());
    tl.setTime(2.0);
    readout = tl.readout();
    CHECK(readout[0].text == "0.2");
    CHECK_FALSE(readout[0].outside);
    CHECK(readout[1].text == "none, 1.5 to 2.5");// between spans: said, not blank
    CHECK(readout[1].missing);
    CHECK(readout[2].text == "closed at 1.25");

    // A row sent again replaces the first, in its place; removing it takes it out.
    tl.setRow(valuesRow("speed", {0.0, 10.0}, {1, 1}));
    CHECK(tl.rows()[0].name == "speed");
    CHECK(tl.range() == std::pair(0.0, 10.0));
    CHECK(tl.removeRow("piece"));
    CHECK_FALSE(tl.removeRow("piece"));
    CHECK(tl.rows().size() == 2);
    tl.setRange(5.0, -1.0);// either way round
    CHECK(tl.range() == std::pair(-1.0, 5.0));
  }

  TEST_CASE("A timeline plays to the end of its range, and reports changes once")
  {
    TimelineState tl;
    tl.setRow(valuesRow("v", {0.0, 2.0}, {0, 1}));
    tl.takeChanged();
    tl.advance(0.5);// not playing
    CHECK(tl.time() == 0.0);
    CHECK_FALSE(tl.takeChanged());
    tl.speed = 2.0;
    tl.setPlaying(true);
    tl.advance(0.5);
    CHECK(tl.time() == 1.0);
    CHECK(tl.takeChanged());
    CHECK_FALSE(tl.takeChanged());
    tl.advance(5.0);
    CHECK(tl.time() == 2.0);
    CHECK_FALSE(tl.playing());// stopped at the end
    tl.setPlaying(true);// from the start again
    CHECK(tl.time() == 0.0);
    tl.setTime(std::numeric_limits<double>::quiet_NaN());// ignored
    CHECK(tl.time() == 0.0);
  }

  TEST_CASE("Timeline calls reach the display, and the time is told to those who asked")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);

    const std::vector<double> times {0.0, 1.0, 2.0};
    const std::vector<float> links {30.0f, 12.0f, 25.0f};
    timelineValues("matches", times, links, {.min = 20.0});
    timelineSpans("piece", std::vector<double> {0.0}, std::vector<double> {1.5}, std::vector<std::string> {"first"});
    timelineEvents("loop", std::vector<double> {1.0});
    CHECK_THROWS_AS(timelineValues("bad", times, std::vector<double> {1.0}), std::invalid_argument);
    CHECK_THROWS_AS(timelineEvents("bad", times, std::vector<std::string> {"one"}), std::invalid_argument);

    std::vector<double> told;
    const size_t id = onTimeChanged([&](double t) { told.push_back(t); });
    setTime(1.0);
    CHECK(currentTime() == 1.0);// at once, before the display has it
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    REQUIRE(channels.timeline.rows().size() == 3);
    CHECK(channels.timeline.rows()[0].min == 20.0);
    CHECK(channels.timeline.time() == 1.0);
    CHECK(told == std::vector<double> {1.0});
    CHECK(channels.timeline.readout()[0].outside);// 12 < 20

    // The user moves it (here directly, as the window does): told, and currentTime() follows.
    channels.timeline.step(1);
    publishTime(channels.timeline);
    CHECK(told == std::vector<double> {1.0, 2.0});
    CHECK(currentTime() == 2.0);
    publishTime(channels.timeline);// no change: not told again
    CHECK(told.size() == 2);

    CHECK(removeTimeCallback(id));
    CHECK_FALSE(removeTimeCallback(id));
    removeTimelineRow("loop");
    setTimeRange(-1.0, 3.0);
    applyQueuedForTests(channels);
    CHECK(channels.timeline.rows().size() == 2);
    CHECK(channels.timeline.range() == std::pair(-1.0, 3.0));
    CHECK(told.size() == 2);
  }

  TEST_CASE("A camera follows the time along its path, and points show near their times")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);

    // A camera moving along x, looking along +z (identity rotation), at 0, 1, 2 and 3 s.
    const std::vector<double> times {0.0, 1.0, 2.0, 3.0};
    std::vector<Isometry3<float>> poses;
    for(double t : times)
      poses.emplace_back(Quaternion<float>::identity(), toVector<float>(float(t), 0, 0));
    CHECK_THROWS_AS(poseTrack("map", "walk", std::vector<double> {0.0}, poses), std::invalid_argument);
    CHECK_THROWS_AS(poseTrack("map", "walk", std::vector<double> {0.0, 2.0, 1.0, 3.0}, poses), std::invalid_argument);
    poseTrack("map", "walk", times, poses, {.size = 0.5f});

    // Points seen at 0 to 3 s, given out of order; one without a time.
    const std::vector<Point<float, 3>> points {toPoint<float>(3, 1, 0), toPoint<float>(0, 1, 0), toPoint<float>(1, 1, 0),
                                               toPoint<float>(2, 1, 0), toPoint<float>(9, 9, 9)};
    const std::vector<double> seen {3.0, 0.0, 1.0, 2.0, std::numeric_limits<double>::quiet_NaN()};
    CHECK_THROWS_AS(timedPoints("map", "seen", points, std::vector<double> {1.0}), std::invalid_argument);
    timedPoints("map", "seen", points, seen, {.window = 0.6});

    setTime(1.2);
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    Viewport3DNode &view = viewport3D(channels.getOrCreateChannel("map"));
    view.setTime(channels.timeline.time());// as the channel's window does each frame

    // The path, and the outline at the pose nearest 1.2 s: the camera at x = 1, its image 0.5 ahead.
    REQUIRE(view.items().contains("walk"));
    CHECK(view.items().at("walk").indices.size() == 6);
    CHECK(view.poseShown("walk") == 1u);
    const Scene3DItem &outline = view.items().at("walk camera");
    REQUIRE(outline.positions.size() == 6);
    CHECK(outline.positions[0].isApprox(Eigen::Vector3f(1, 0, 0)));
    CHECK(outline.positions[1].z() == 0.5f);
    CHECK(outline.positions[5].y() < outline.positions[1].y());// the up mark is above the image (y is down)
    view.setTime(2.9);
    CHECK(view.poseShown("walk") == 3u);
    CHECK(view.items().at("walk camera").positions[0].isApprox(Eigen::Vector3f(3, 0, 0)));
    view.setTime(-5.0);
    CHECK(view.poseShown("walk") == 0u);

    // The points, sorted by time without the one with none; those within 0.6 s of the time are shown.
    const Scene3DItem &cloud = view.items().at("seen");
    CHECK(cloud.times == std::vector<double> {0.0, 1.0, 2.0, 3.0});
    CHECK(cloud.positions[0].x() == 0.0f);
    CHECK(cloud.positions[3].x() == 3.0f);
    view.setTime(1.2);
    CHECK(view.shownPoints(cloud) == std::pair<size_t, size_t>(1, 2));
    view.setTime(1.5);
    CHECK(view.shownPoints(cloud) == std::pair<size_t, size_t>(1, 3));
    view.setTime(10.0);
    CHECK(view.shownPoints(cloud).first == view.shownPoints(cloud).second);// none
    CHECK(view.setTimeWindow("seen", std::numeric_limits<double>::infinity()));
    CHECK(view.shownPoints(cloud) == std::pair<size_t, size_t>(0, 4));
    CHECK_FALSE(view.setTimeWindow("walk", 1.0));// lines have no times
    CHECK(view.bounds()->max(0) >= 3.0f);// all are fitted, shown or not

    // The view says what it isn't drawing: the point left out for having no time, those away from the time, and
    // what's hidden.
    view.setTime(1.2);
    CHECK(view.setTimeWindow("seen", 0.6));
    auto notes = view.notes();
    CHECK(std::find(notes.begin(), notes.end(), "seen: 1 of 4 points, those within 0.6 of the time") != notes.end());
    CHECK(std::find(notes.begin(), notes.end(), "seen: 1 left out (without a time)") != notes.end());
    view.setVisible("walk camera", false);
    notes = view.notes();
    CHECK(notes.front() == "hidden: walk camera");
    view.setVisible("walk camera", true);

    // Removing the track removes its outline.
    CHECK(view.removeItem("walk"));
    CHECK_FALSE(view.items().contains("walk camera"));
  }

  TEST_CASE("A mesh shows only the faces near the time, textured or not")
  {
    setHeadless(true);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    // Five faces along x, seen at 4, 0, 2, NaN and 1 s; faces 0, 2 and 4 on texture 1, 1 on texture 0, and 3 on
    // a texture that isn't there.
    std::vector<Vertex<float>> vertices;
    for(int i = 0; i < 7; ++i)
      vertices.emplace_back(toPoint<float>(float(i), float(i % 2), 0));
    const auto rc = [](float r, float c) { return toPoint<float>(r, c); };
    const uint8_t texOf[5] = {1, 0, 1, 9, 1};
    std::vector<Tri<float>> faces;
    for(unsigned f = 0; f < 5; ++f)
      faces.emplace_back(f, f + 1, f + 2, rc(0, float(f)), rc(0, 0), rc(1, 0), texOf[f]);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const std::vector<double> seen {4.0, 0.0, 2.0, nan, 1.0};
    Array<PixelRGB8, 2> image({2, 2});
    TexTriMesh<float> mesh(vertices, faces, {image, image});
    CHECK_THROWS_AS(timedMesh("map", "room", mesh, std::vector<double> {1.0}), std::invalid_argument);
    timedMesh("map", "room", mesh, seen, {.window = 1.1});
    // The same, untextured; face 3 is drawn but never shown (no time).
    timedMesh("map", "plain", TriMesh<float>(mesh), seen, {.window = 1.1});

    setTime(1.5);
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    Viewport3DNode &view = viewport3D(channels.getOrCreateChannel("map"));
    view.setTime(channels.timeline.time());// as the channel's window does each frame
    REQUIRE(view.items().contains("room"));
    const Scene3DItem &room = view.items().at("room");
    // Texture 0: face 1 (0 s). Texture 1: faces 4, 2, 0 (1, 2, 4 s). Face 3 has neither a texture nor a time.
    CHECK(room.textureFaces == std::vector<uint32_t> {0, 1, 4});
    CHECK(room.times == std::vector<double> {0.0, 1.0, 2.0, 4.0});
    CHECK(room.positions[3].x() == 4.0f);// texture 1's first face is face 4
    CHECK(room.texcoords[3].x() == 4.0f);// with its texture coordinates
    CHECK(room.leftOut == 1);
    // Within 1.1 of 1.5 s: 1 s and 2 s, both texture 1's.
    CHECK(view.shownIn(room, 0, 1).first == view.shownIn(room, 0, 1).second);
    CHECK(view.shownIn(room, 1, 4) == std::pair<size_t, size_t>(1, 3));
    CHECK(view.shownCount(room) == std::pair<size_t, size_t>(2, 4));

    const Scene3DItem &plain = view.items().at("plain");
    CHECK(plain.times == std::vector<double> {0.0, 1.0, 2.0, 4.0});
    CHECK(plain.indices.size() == 12);
    CHECK(plain.indices[0] == 1u);// face 1 first
    CHECK(plain.indices[3] == 4u);// then face 4
    CHECK(view.shownPoints(plain) == std::pair<size_t, size_t>(1, 3));
    const auto notes = view.notes();
    CHECK(std::find(notes.begin(), notes.end(), "plain: 2 of 4 faces, those within 1.1 of the time") != notes.end());
    CHECK(std::find(notes.begin(), notes.end(), "plain: 1 left out (faces without a time)") != notes.end());
    CHECK(std::find(notes.begin(), notes.end(), "room: 1 left out (faces with vertices or textures that aren't there)") != notes.end());
    // Fitting what's shown: faces 4 (vertices 4 to 6) and 2 (2 to 4) of each, so x 2 to 6 of 0 to 6.
    CHECK(view.hasTimeWindow());
    REQUIRE(view.shownBounds(1.0f));
    CHECK(view.shownBounds(1.0f)->min(0) == 2.0f);
    CHECK(view.shownBounds(1.0f)->max(0) == 6.0f);
    CHECK(view.bounds()->min(0) == 0.0f);
    FitView3D fit("map");
    fit.shownOnly = true;
    fit.apply(channels);
    CHECK(view.camera.target.x() == 4.0f);
    // Untimed items, such as a camera's whole path, aren't fitted while something follows the time; the camera's
    // outline at the time is.
    Scene3DItem far;
    far.kind = Scene3DItem::Kind::Lines;
    far.positions = {Eigen::Vector3f(-100, 0, 0), Eigen::Vector3f(100, 0, 0)};
    far.indices = {0, 1};
    view.setItem("far path", far);
    CHECK(view.shownBounds(1.0f)->max(0) == 6.0f);
    PoseTrack3D track;
    track.times = {1.5};
    track.rotations = {Eigen::Matrix3f::Identity()};
    track.centres = {Eigen::Vector3f(10, 0, 0)};
    track.size = 0.5f;
    view.setPoseTrack("walk", track);
    CHECK(view.shownBounds(1.0f)->max(0) >= 10.0f);
    CHECK(view.shownBounds(1.0f)->max(0) < 11.0f);
    CHECK(view.shownBounds(1.0f)->min(0) == 2.0f);
    view.removeItem("walk");
    view.removeItem("far path");
    view.setTime(100.0);
    CHECK_FALSE(view.shownBounds(1.0f));// nothing drawn
    view.setTime(1.5);

    CHECK(view.setTimeWindow("room", std::numeric_limits<double>::infinity()));
    CHECK(view.shownCount(room) == std::pair<size_t, size_t>(4, 4));
  }

  TEST_CASE("A camera view projects the scene as the camera's pinhole does")
  {
    // A camera at (1, 2, 3) turned about each axis, looking at points ahead; each view's up rotation.
    const Eigen::Matrix3f r = (Eigen::AngleAxisf(0.3f, Eigen::Vector3f::UnitZ()) * Eigen::AngleAxisf(-0.2f, Eigen::Vector3f::UnitY())
                               * Eigen::AngleAxisf(0.1f, Eigen::Vector3f::UnitX()))
                                .toRotationMatrix();
    const Eigen::Vector3f c(1, 2, 3);
    const CameraIntrinsics k {.fx = 500, .fy = 520, .cx = 330.5f, .cy = 235.0f, .width = 640, .height = 480};
    for(UpAxis up : {UpAxis::PlusY, UpAxis::MinusY, UpAxis::PlusZ, UpAxis::MinusZ}) {
      for(bool minusOneToOne : {false, true}) {
        const Eigen::Matrix4f proj = cameraProjection(k, 0.1f, 100.0f, minusOneToOne);
        const Eigen::Matrix4f view = cameraViewMatrix(r, c, up);
        Eigen::Matrix4f model = Eigen::Matrix4f::Identity();
        model.topLeftCorner<3, 3>() = upRotation(up);// as the items are drawn
        for(const Eigen::Vector3f &inCamera : {Eigen::Vector3f(0, 0, 5), Eigen::Vector3f(1.0f, -0.5f, 4.0f), Eigen::Vector3f(-2.0f, 1.5f, 9.0f)}) {
          const Eigen::Vector3f world = r * inCamera + c;
          const Eigen::Vector4f clip = proj * view * model * world.homogeneous();
          const Eigen::Vector3f ndc = clip.head<3>() / clip.w();
          // Back to pixels (centres at whole numbers), and as the pinhole puts them.
          const float x = (ndc.x() + 1.0f) * 0.5f * float(k.width) - 0.5f;
          const float y = (1.0f - ndc.y()) * 0.5f * float(k.height) - 0.5f;
          CHECK(std::abs(x - (k.fx * inCamera.x() / inCamera.z() + k.cx)) < 1e-3f);
          CHECK(std::abs(y - (k.fy * inCamera.y() / inCamera.z() + k.cy)) < 1e-3f);
          CHECK(clip.w() > 0.0f);
        }
        // Depth: near to the bottom of the range, far to 1.
        const Eigen::Vector4f nearClip = proj * Eigen::Vector4f(0, 0, 0.1f, 1);
        const Eigen::Vector4f farClip = proj * Eigen::Vector4f(0, 0, 100.0f, 1);
        CHECK(std::abs(nearClip.z() / nearClip.w() - (minusOneToOne ? -1.0f : 0.0f)) < 1e-4f);
        CHECK(std::abs(farClip.z() / farClip.w() - 1.0f) < 1e-4f);
      }
    }

    // The command: a channel of its own, following the time; intrinsics that can't be used are refused.
    setHeadless(true);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    CHECK_THROWS_AS(cameraView("seen", "map", "walk", CameraIntrinsics {}), std::invalid_argument);
    CHECK_THROWS_AS(cameraView("map", "map", "walk", k), std::invalid_argument);
    std::vector<Isometry3<float>> poses;
    for(int i = 0; i < 3; ++i)
      poses.emplace_back(Quaternion<float>::identity(), toVector<float>(float(i), 0, 0));
    poseTrack("map", "walk", std::vector<double> {0.0, 1.0, 2.0}, poses);
    cameraView("seen", "map", "walk", k);
    setTime(1.2);
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    auto *node = dynamic_cast<CameraViewNode *>(channels.getOrCreateChannel("seen").sceneContent.get());
    REQUIRE(node != nullptr);
    CHECK(node->sceneChannel == "map");
    CHECK(node->track == "walk");
    CHECK(node->intrinsics.fy == 520.0f);
    Viewport3DNode &scene = viewport3D(channels.getOrCreateChannel("map"));
    scene.setTime(channels.timeline.time());
    CHECK(scene.poseAt("walk") == 1u);
    CHECK_FALSE(scene.poseAt("none"));
    REQUIRE(scene.poseTrack("walk") != nullptr);
    CHECK(scene.poseTrack("walk")->centres[1].x() == 1.0f);
  }

  TEST_CASE("Clicking a camera's path picks the time there")
  {
    // A path from (0, 0, 0) to (2, 0, 4) and on, at 10, 11 and 13 s, seen with each way up.
    PoseTrack3D track;
    track.times = {10.0, 11.0, 13.0};
    track.rotations.assign(3, Eigen::Matrix3f::Identity());
    track.centres = {Eigen::Vector3f(0, 0, 0), Eigen::Vector3f(2, 0, 4), Eigen::Vector3f(4, 1, 4)};
    for(UpAxis up : {UpAxis::PlusY, UpAxis::PlusZ}) {
      Viewport3DNode view;
      view.setUp(up);
      view.setPoseTrack("walk", track);
      view.setViewportRect(0, 0, 400, 300);
      view.fitCamera();
      // A pose: its own time.
      const auto pose = view.toPixel(track.centres[1]);
      REQUIRE(pose);
      auto pick = view.pickPath(pose->x(), pose->y());
      REQUIRE(pick);
      CHECK(pick->track == "walk");
      CHECK(std::abs(pick->time - 11.0) < 1e-6);
      CHECK(pick->pixels < 0.01f);
      // 30 % of the way from the first pose to the second in 3D (not on screen): 10.3 s.
      const auto between = view.toPixel(track.centres[0] + 0.3f * (track.centres[1] - track.centres[0]));
      REQUIRE(between);
      pick = view.pickPath(between->x(), between->y());
      REQUIRE(pick);
      CHECK(std::abs(pick->time - 10.3) < 1e-3);
      // Away from the path, or with it hidden: nothing.
      CHECK_FALSE(view.pickPath(between->x() + 40.0f, between->y() + 40.0f));
      view.setVisible("walk", false);
      CHECK_FALSE(view.pickPath(between->x(), between->y()));
    }

    // Out along x from 0 to 10 s, and back beside itself from 10 to 20 s: where both pass, the pass nearest the
    // view's time is picked, at the nearest point on screen of that pass.
    PoseTrack3D there;
    for(int i = 0; i <= 8; ++i) {
      there.times.push_back(2.5 * i);
      there.centres.push_back(i <= 4 ? Eigen::Vector3f(float(i), 0, 0) : Eigen::Vector3f(float(8 - i), 0.02f, 0));
    }
    there.rotations.assign(there.times.size(), Eigen::Matrix3f::Identity());
    Viewport3DNode view;
    view.setPoseTrack("walk", there);
    view.setViewportRect(0, 0, 400, 300);
    view.fitCamera();
    const auto middle = view.toPixel(Eigen::Vector3f(2.0f, 0.0f, 0.0f));
    REQUIRE(middle);
    view.setTime(2.0);
    auto pick = view.pickPath(middle->x(), middle->y());
    REQUIRE(pick);
    CHECK(pick->passes == 2);
    CHECK(std::abs(pick->time - 5.0) < 0.2);
    CHECK((pick->world - Eigen::Vector3f(2.0f, 0.0f, 0.0f)).norm() < 0.05f);
    CHECK((pick->pixel - *middle).norm() <= pick->pixels + 1e-3f);
    view.setTime(18.0);
    pick = view.pickPath(middle->x(), middle->y());
    REQUIRE(pick);
    CHECK(std::abs(pick->time - 15.0) < 0.2);
    CHECK(pick->world.y() > 0.01f);
    // Near the far end, where the path turns, it's one pass.
    const auto end = view.toPixel(Eigen::Vector3f(4.0f, 0.0f, 0.0f));
    REQUIRE(end);
    pick = view.pickPath(end->x(), end->y());
    REQUIRE(pick);
    CHECK(pick->passes == 1);
    CHECK(std::abs(pick->time - 10.0) < 0.2);
  }

  TEST_CASE("An image sequence shows the frame nearest the time, reading ahead")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    setTime(0.0);

    // A stream of 20 frames, frame n all n, read on the sequence's thread; what's read and shown is noted.
    std::mutex mutex;
    std::vector<std::int64_t> reads;
    std::vector<float> shown;
    detail::SequenceSource source;
    source.read = [&](std::int64_t n) -> std::optional<std::any> {
      std::lock_guard lock(mutex);
      reads.push_back(n);
      if(n >= 18)
        return std::nullopt;// the stream ends early
      return std::any(float(n));
    };
    source.show = [&](const std::any &frame) {
      std::lock_guard lock(mutex);
      shown.push_back(std::any_cast<float>(frame));
    };
    std::vector<double> times(20);
    for(size_t i = 0; i < times.size(); ++i)
      times[i] = 0.5 * double(i);// a frame every 0.5 s
    CHECK_THROWS_AS(detail::startImageSequence("pictures", {1.0, 1.0}, source), std::invalid_argument);
    detail::startImageSequence("pictures", times, source);

    auto waitFor = [&](std::int64_t frame) {
      for(int i = 0; i < 400 && imageSequenceShown("pictures") != frame; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      return imageSequenceShown("pictures") == frame;
    };
    auto readCount = [&](std::int64_t n) {
      std::lock_guard lock(mutex);
      return std::count(reads.begin(), reads.end(), n);
    };
    CHECK(waitFor(0));
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    // The frames are on the timeline: its range, steps and readout.
    REQUIRE(channels.timeline.frames().contains("pictures"));
    CHECK(channels.timeline.range() == std::pair(0.0, 9.5));
    CHECK_FALSE(channels.timeline.empty());
    channels.timeline.setTime(3.1);// the user drags to 3.1 s: frame 6
    publishTime(channels.timeline);
    CHECK(waitFor(6));
    CHECK(channels.timeline.readout().back().text == "frame 6 of 20");
    channels.timeline.step(1);// one frame on
    CHECK(channels.timeline.time() == 3.5);
    publishTime(channels.timeline);
    CHECK(waitFor(7));
    // Frame 7 was read ahead while 6 was shown: read once.
    for(int i = 0; i < 100 && readCount(9) == 0; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(readCount(7) == 1);
    CHECK(readCount(9) == 1);// read ahead of 7
    // Back to 6: kept, not read again.
    setTime(3.0);
    applyQueuedForTests(channels);// the display takes the time, and tells the sequence
    CHECK(waitFor(6));
    CHECK(readCount(6) == 1);
    // Past what the stream has: nothing new shown, and no harm.
    setTime(9.5);
    applyQueuedForTests(channels);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(imageSequenceShown("pictures") == 6);
    {
      std::lock_guard lock(mutex);
      CHECK(shown.back() == 6.0f);
    }

    CHECK(stopImageSequence("pictures"));
    CHECK_FALSE(stopImageSequence("pictures"));
    applyQueuedForTests(channels);
    CHECK(channels.timeline.empty());
  }

  TEST_CASE("Missing values and gaps between spans are said, not left blank")
  {
    TimelineState tl;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    TimelineRow height;
    height.name = "height";
    height.times = {0, 1, 2, 3, 4, 5};
    height.values = {1.0, nan, nan, 1.5, 2.0, nan};
    tl.setRow(height);
    TimelineRow floor;
    floor.name = "floor";
    floor.kind = TimelineRow::Kind::Spans;
    floor.times = {0.0, 3.5};
    floor.ends = {2.2, 5.0};// nothing from 2.2 to 3.5 (the stairs)
    floor.labels = {"ground", "first"};
    tl.setRow(floor);

    const TimelineRow &h = tl.rows()[0];
    CHECK(h.missingCount() == 3);
    CHECK(h.missingStretches() == std::vector<std::pair<double, double>> {{0.0, 3.0}, {4.0, 5.0}});
    CHECK(tl.rows()[1].missingStretches() == std::vector<std::pair<double, double>> {{2.2, 3.5}});

    tl.setTime(1.9);// nearest sample 2: missing; between the floors
    auto r = tl.readout();
    CHECK(r[0].text == "missing");
    CHECK(r[0].missing);
    CHECK_FALSE(r[0].outside);
    CHECK(r[1].text == "ground");// still in the ground floor's span, until 2.2
    tl.setTime(2.9);
    r = tl.readout();
    CHECK(r[0].text == "1.5");
    CHECK_FALSE(r[0].missing);
    CHECK(r[1].text == "none, 2.2 to 3.5");
    CHECK(r[1].missing);
    tl.setTime(4.0);
    CHECK(tl.readout()[1].text == "first");
  }
}// namespace Ravl2::DebugDisplay
