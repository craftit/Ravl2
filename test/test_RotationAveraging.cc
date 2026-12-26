#include <cmath>
#include <limits>
#include <numbers>
#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Geometry/Quaternion.hh"
#include "Ravl2/LeastSquares/RotationAveraging.hh"

namespace
{
  using namespace Ravl2;
  using Matrix3T = Matrix<double, 3, 3>;
  using Vector3T = Vector<double, 3>;

  Matrix3T randomRotation(std::mt19937 &rng)
  {
    std::normal_distribution<double> g;
    Quaternion<double> q(g(rng), g(rng), g(rng), g(rng));
    q.normalise();
    return q.toMatrix();
  }

  //! The angle of a rotation, by its quaternion (acos of the trace loses precision near zero).
  double angleOf(const Matrix3T &m)
  {
    Quaternion<double> q = Quaternion<double>::fromMatrix(m);
    q.normalise();
    return q.rotationVector().norm();
  }

  constexpr double degree = std::numbers::pi / 180.0;

  //! Random views and pairs among them, about 'perView' pairs each; a share of them replaced by random turns.
  struct Graph {
    std::vector<Matrix3T> truth;
    std::vector<RelativeTurn> pairs;
    std::vector<bool> wrong;
  };
  Graph makeGraph(size_t views, size_t perView, double noise, double wrongShare, unsigned seed)
  {
    std::mt19937 rng {seed};
    std::normal_distribution<double> g;
    std::uniform_real_distribution<double> u(0, 1);
    Graph graph;
    for(size_t v = 0; v < views; v++)
      graph.truth.push_back(randomRotation(rng));
    const double perAxis = noise / std::sqrt(3.0);
    for(size_t k = 0; k < views * perView / 2; k++) {
      const size_t a = rng() % views;
      const size_t b = rng() % views;
      if(a == b)
        continue;
      Matrix3T turn = graph.truth[b] * graph.truth[a].transpose();
      const bool wrong = u(rng) < wrongShare;
      if(wrong)
        turn = randomRotation(rng);
      else
        turn = Quaternion<double>::fromRotationVector(Vector3T(g(rng) * perAxis, g(rng) * perAxis, g(rng) * perAxis)).toMatrix() * turn;
      graph.pairs.push_back({a, b, turn, 1.0 + double(rng() % 100)});
      // A random turn may happen to be nearly right.
      graph.wrong.push_back(angleOf(turn * graph.truth[a] * graph.truth[b].transpose()) > 5 * noise + 0.5 * degree);
    }
    return graph;
  }

  //! The largest error of a view against the truth, with the component's frame aligned to the truth's.
  double worstError(const RotationAveraging &result, const std::vector<Matrix3T> &truth)
  {
    Matrix3T sum = Matrix3T::Zero();
    for(size_t v = 0; v < truth.size(); v++)
      if(result.components[v] == 0)
        sum += truth[v].transpose() * *result.rotations[v];
    Eigen::JacobiSVD<Matrix3T> svd(sum, Eigen::ComputeFullU | Eigen::ComputeFullV);
    const Matrix3T align = svd.matrixU() * svd.matrixV().transpose();
    double worst = 0;
    for(size_t v = 0; v < truth.size(); v++)
      if(result.components[v] == 0)
        worst = std::max(worst, angleOf(truth[v].transpose() * *result.rotations[v] * align.transpose()));
    return worst;
  }
}// namespace

TEST_CASE("averageRotations recovers exact turns with a third of the pairs wrong")
{
  const Graph graph = makeGraph(60, 16, 0.0, 0.3, 3);
  const RotationAveraging result = averageRotations(graph.pairs, graph.truth.size());
  REQUIRE(result.largest == graph.truth.size());
  // View 0 holds the frame: each view's rotation is its turn from view 0's camera.
  for(size_t v = 0; v < graph.truth.size(); v++) {
    REQUIRE(result.rotations[v]);
    CHECK(angleOf(graph.truth[v] * graph.truth[0].transpose() * result.rotations[v]->transpose()) < 1e-6);
  }
  for(size_t p = 0; p < graph.pairs.size(); p++) {
    CHECK(result.inliers[p] == !graph.wrong[p]);
    if(!graph.wrong[p])
      CHECK(result.errors[p] < 1e-6);
  }
}

TEST_CASE("averageRotations repairs views most of whose pairs are wrong, the first view too")
{
  Graph graph = makeGraph(60, 16, 1.0 * degree, 0.1, 5);
  std::mt19937 rng {9};
  size_t corrupted = 0;
  for(size_t p = 0; p < graph.pairs.size(); p++) {
    const bool touches = graph.pairs[p].first == 0 || graph.pairs[p].second == 0;
    if(touches && !graph.wrong[p] && rng() % 10 < 8) {
      graph.pairs[p].turn = randomRotation(rng);
      graph.pairs[p].weight = 1000.0;// so the best-supported tree takes them
      graph.wrong[p] = true;
      corrupted++;
    }
  }
  // A start that goes wrong at view 0: the best-supported tree alone, without the triangles' help.
  RotationAveragingOptions options;
  options.startTrees = 1;
  options.triangleThreshold = 0;
  REQUIRE(corrupted > 5);
  const RotationAveraging result = averageRotations(graph.pairs, graph.truth.size(), options);
  CHECK(worstError(result, graph.truth) < 2.0 * degree);
  REQUIRE(result.rotations[0]);
  CHECK((*result.rotations[0] - Matrix3T::Identity()).norm() < 1e-12);// still holding the frame
  // Without the repair, view 0 is wrong (so the repair moves view 0, and the frame must be held again after).
  RotationAveragingOptions noRepair = options;
  noRepair.repairRounds = 0;
  const RotationAveraging unrepaired = averageRotations(graph.pairs, graph.truth.size(), noRepair);
  size_t viewsOff = 0;
  for(size_t v = 1; v < graph.truth.size(); v++)
    viewsOff += angleOf(graph.truth[v] * graph.truth[0].transpose() * unrepaired.rotations[v]->transpose()) > 0.1 ? 1u : 0u;
  CHECK(viewsOff * 2 > graph.truth.size());// against view 0, most others are off
}

TEST_CASE("averageRotations stands 40 percent wrong pairs with 1 degree of noise")
{
  for(unsigned seed = 1; seed <= 4; seed++) {
    CAPTURE(seed);
    const Graph graph = makeGraph(100, 20, 1.0 * degree, 0.4, seed);
    const RotationAveraging result = averageRotations(graph.pairs, graph.truth.size());
    REQUIRE(result.largest == graph.truth.size());
    CHECK(worstError(result, graph.truth) < 2.0 * degree);
    // The kernel's scale from the data: about the error of a right pair.
    CHECK(result.sigma > 1.0 * degree);
    CHECK(result.sigma < 4.0 * degree);
    size_t right = 0;
    size_t rightKept = 0;
    size_t kept = 0;
    size_t wrongKept = 0;
    for(size_t p = 0; p < graph.pairs.size(); p++) {
      right += graph.wrong[p] ? 0u : 1u;
      rightKept += !graph.wrong[p] && result.inliers[p] ? 1u : 0u;
      kept += result.inliers[p] ? 1u : 0u;
      wrongKept += graph.wrong[p] && result.inliers[p] ? 1u : 0u;
    }
    CHECK(rightKept * 100 > right * 99);
    CHECK(wrongKept * 100 < kept);
  }
}

TEST_CASE("averageRotations on sparse graphs: few views off, nearly all ones their pairs can't decide")
{
  // About 8 pairs a view, 30% wrong: some views have no more right pairs than wrong, and can be off.
  size_t off = 0;
  size_t offDecidable = 0;
  for(unsigned seed = 1; seed <= 4; seed++) {
    const Graph graph = makeGraph(100, 8, 1.0 * degree, 0.3, seed);
    const RotationAveraging result = averageRotations(graph.pairs, graph.truth.size());
    Matrix3T sum = Matrix3T::Zero();
    for(size_t v = 0; v < graph.truth.size(); v++)
      if(result.components[v] == 0)
        sum += graph.truth[v].transpose() * *result.rotations[v];
    Eigen::JacobiSVD<Matrix3T> svd(sum, Eigen::ComputeFullU | Eigen::ComputeFullV);
    const Matrix3T align = svd.matrixU() * svd.matrixV().transpose();
    for(size_t v = 0; v < graph.truth.size(); v++) {
      const double error = angleOf(graph.truth[v].transpose() * *result.rotations[v] * align.transpose());
      if(result.components[v] != 0 || error < 2.0 * degree)
        continue;
      off++;
      size_t right = 0;
      size_t wrong = 0;
      for(size_t p = 0; p < graph.pairs.size(); p++)
        if(graph.pairs[p].first == v || graph.pairs[p].second == v)
          (graph.wrong[p] ? wrong : right)++;
      // Off by more than noise, though its own pairs say which is right. (A few small groups of views can be
      // tied to the rest only by wrong pairs, and turn together.)
      offDecidable += right > wrong + 1 && error > 10.0 * degree ? 1u : 0u;
    }
  }
  INFO("views off " << off << ", of which far off with at least two more right pairs than wrong " << offDecidable);
  CHECK(off < 30);// of 400; one tree alone leaves several times as many
  CHECK(offDecidable < 3);
}

TEST_CASE("averageRotations solves each component alone and leaves out bad pairs")
{
  std::mt19937 rng {7};
  std::vector<Matrix3T> truth;
  for(size_t v = 0; v < 12; v++)
    truth.push_back(randomRotation(rng));
  auto turn = [&](size_t a, size_t b) { return Matrix3T(truth[b] * truth[a].transpose()); };
  std::vector<RelativeTurn> pairs;
  // Views 0 to 5, a ring with chords; views 7 to 9, a triangle; view 1 to 2 twice.
  for(size_t v = 0; v < 6; v++)
    pairs.push_back({v, (v + 1) % 6, turn(v, (v + 1) % 6), 10.0});
  pairs.push_back({0, 3, turn(0, 3), 5.0});
  pairs.push_back({1, 2, turn(1, 2), 1.0});
  pairs.push_back({7, 8, turn(7, 8), 1.0});
  pairs.push_back({8, 9, turn(8, 9), 1.0});
  pairs.push_back({9, 7, turn(9, 7), 1.0});
  const size_t good = pairs.size();
  Matrix3T reflection = turn(0, 4);
  reflection.col(2) *= -1.0;
  Matrix3T notFinite = turn(0, 4);
  notFinite(1, 1) = std::numeric_limits<double>::quiet_NaN();
  pairs.push_back({0, 12, turn(0, 1), 1.0});// a view out of range
  pairs.push_back({11, 11, Matrix3T::Identity(), 1.0});// a view paired with itself
  pairs.push_back({0, 4, reflection, 1.0});
  pairs.push_back({0, 4, notFinite, 1.0});
  pairs.push_back({0, 10, turn(0, 10), 0.0});// no weight

  const RotationAveraging result = averageRotations(pairs, 12);
  CHECK(result.largest == 6);
  for(size_t v = 0; v < 6; v++) {
    CHECK(result.components[v] == 0);
    REQUIRE(result.rotations[v]);
    CHECK(angleOf(turn(0, v) * result.rotations[v]->transpose()) < 1e-9);
  }
  for(size_t v = 7; v < 10; v++) {
    CHECK(result.components[v] == 1);
    REQUIRE(result.rotations[v]);
    CHECK(angleOf(turn(7, v) * result.rotations[v]->transpose()) < 1e-9);// view 7 holds its frame
  }
  for(const size_t v : {6u, 10u, 11u}) {
    CHECK(result.components[v] == std::numeric_limits<size_t>::max());
    CHECK_FALSE(result.rotations[v]);
  }
  for(size_t p = 0; p < pairs.size(); p++) {
    CAPTURE(p);
    CHECK(result.inliers[p] == (p < good));
    CHECK(std::isnan(result.errors[p]) == (p >= good));
  }

  const RotationAveraging none = averageRotations(std::span<const RelativeTurn>(), 3);
  CHECK(none.largest == 0);
  CHECK_FALSE(none.rotations[0]);
}

TEST_CASE("averageRotations gives the same bits each run")
{
  const Graph graph = makeGraph(50, 12, 1.0 * degree, 0.2, 11);
  const RotationAveraging a = averageRotations(graph.pairs, graph.truth.size());
  const RotationAveraging b = averageRotations(graph.pairs, graph.truth.size());
  for(size_t v = 0; v < graph.truth.size(); v++) {
    REQUIRE(a.rotations[v]);
    CHECK(*a.rotations[v] == *b.rotations[v]);
  }
  CHECK(a.errors == b.errors);
}
