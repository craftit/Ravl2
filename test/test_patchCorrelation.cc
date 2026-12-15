// warpCorrelationSums against the general warp it replaces on its fast path.

#include <cmath>
#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/Image/PatchCorrelation.hh"
#include "Ravl2/Image/Warp.hh"

namespace Ravl2
{
  namespace
  {
    //! The reference: warp with Leave, adding each (patch, sample) pair.
    template <typename SourceT, typename TransformT>
    CorrelationSums referenceSums(const Array<uint8_t, 2> &patch, const SourceT &source, const TransformT &transform)
    {
      CorrelationSums sums;
      auto target = clone(patch);
      warp<WarpWrapMode::Leave>(target, source, transform, uint8_t(0),
                                [&sums](const auto &a, const auto &b) { sums.add(double(a), double(b)); });
      return sums;
    }

    //! Exact sums: positions and bilinear sampling in double, from the transform's own matrix.
    template <typename SourceT>
    CorrelationSums exactSums(const Array<uint8_t, 2> &patch, const SourceT &source, const Matrix<double, 3, 3> &h)
    {
      CorrelationSums sums;
      for(int r : patch.range(0))
        for(int c : patch.range(1)) {
          const double w = h(2, 0) * r + h(2, 1) * c + h(2, 2);
          const double sr = (h(0, 0) * r + h(0, 1) * c + h(0, 2)) / w;
          const double sc = (h(1, 0) * r + h(1, 1) * c + h(1, 2)) / w;
          const int ir = int(std::floor(sr)), ic = int(std::floor(sc));
          const double u = sr - ir, v = sc - ic;
          const double upper = source[ir][ic] + v * (source[ir][ic + 1] - source[ir][ic]);
          const double lower = source[ir + 1][ic] + v * (source[ir + 1][ic + 1] - source[ir + 1][ic]);
          sums.add(double(patch[r][c]), upper + u * (lower - upper));
        }
      return sums;
    }

    Matrix<double, 3, 3> matrixOf(const Projection<float, 2> &projection) { return projection.homography().cast<double>(); }

    Matrix<double, 3, 3> matrixOf(const Affine<float, 2> &affine)
    {
      Matrix<double, 3, 3> m = Matrix<double, 3, 3>::Identity();
      m.topLeftCorner<2, 2>() = affine.SRMatrix().cast<double>();
      m.topRightCorner<2, 1>() = affine.translation().cast<double>();
      return m;
    }

    Array<uint8_t, 2> texturedImage(const IndexRange<2> &range, unsigned seed)
    {
      std::mt19937 rng(seed);
      Array<uint8_t, 2> image(range);
      for(int r : range.range(0))
        for(int c : range.range(1))
          image[r][c] = uint8_t(std::clamp(128.0 + 60.0 * std::sin(r * 0.11) * std::cos(c * 0.07) + double(rng() % 40), 0.0, 255.0));
      return image;
    }

    Matrix<float, 3, 3> nearSimilarity(std::mt19937 &rng, float row, float col, float perspective)
    {
      std::uniform_real_distribution<float> jitter(-1.0f, 1.0f);
      const float scale = 1.0f + 0.2f * jitter(rng);
      const float angle = 0.3f * jitter(rng);
      Matrix<float, 3, 3> m;
      m << scale * std::cos(angle), -scale * std::sin(angle), row,
        scale * std::sin(angle), scale * std::cos(angle), col,
        perspective * jitter(rng), perspective * jitter(rng), 1.0f;
      return m;
    }

    //! ZNCC is checked for patches of a dozen pixels or more; with two it is ill-conditioned. The kernel is held
    //! to exact sums at 1e-4; warp(), which steps positions along a row in float, is itself up to ~1.4e-4 off.
    void checkClose(const CorrelationSums &fast, const CorrelationSums &reference, const CorrelationSums &exact)
    {
      CHECK(fast.n == reference.n);
      if(reference.n >= 12) {
        CHECK(std::abs(fast.zncc() - exact.zncc()) < 1e-4);
        CHECK(std::abs(fast.zncc() - reference.zncc()) < 3e-4);
      }
      CHECK(std::abs(fast.a - reference.a) <= 1e-9 * reference.a);
      CHECK(std::abs(fast.aa - reference.aa) <= 1e-9 * reference.aa);
      CHECK(std::abs(fast.b - reference.b) <= 1e-4 * reference.b);
      CHECK(std::abs(fast.bb - reference.bb) <= 1e-4 * reference.bb);
      CHECK(std::abs(fast.ab - reference.ab) <= 1e-4 * reference.ab);
    }
  }// namespace

  TEST_CASE("warpCorrelationSums agrees with warp under projections and affine transforms")
  {
    // Offset origins on both: patch centred on 0, the image's range starting at negative and odd values.
    const auto source = texturedImage(IndexRange<2>({{-31, 450}, {17, 660}}), 3);
    std::mt19937 rng(7);
    for(int radius : {0, 1, 2, 9, 10}) {
      const auto patchImage = texturedImage(IndexRange<2>({{-radius, radius}, {-radius, radius + 1}}), unsigned(11 + radius));
      const CorrelationPatch patch(patchImage);
      CHECK(patch.size() == std::size_t(patchImage.range().area()));
      std::uniform_real_distribution<float> rowPos(0.0f, 400.0f), colPos(60.0f, 620.0f);
      for(int k = 0; k < 200; ++k) {
        INFO("radius " << radius << " pose " << k);
        const Projection<float, 2> projection(nearSimilarity(rng, rowPos(rng), colPos(rng), 0.001f));
        const auto fast = warpCorrelationSums(patch, source, projection);
        REQUIRE(fast.has_value());
        checkClose(*fast, referenceSums(patchImage, source, projection), exactSums(patchImage, source, matrixOf(projection)));

        const Matrix<float, 3, 3> m = nearSimilarity(rng, rowPos(rng), colPos(rng), 0.0f);
        const Affine<float, 2> affine(m.topLeftCorner<2, 2>(), m.topRightCorner<2, 1>());
        const auto fastAffine = warpCorrelationSums(patch, source, affine);
        REQUIRE(fastAffine.has_value());
        checkClose(*fastAffine, referenceSums(patchImage, source, affine), exactSums(patchImage, source, matrixOf(affine)));
      }
    }
  }

  TEST_CASE("warpCorrelationSums reads views and finds a patch where it was cut from")
  {
    const auto image = texturedImage(IndexRange<2>({{0, 199}, {0, 299}}), 5);
    const IndexRange<2> cut({{60, 78}, {100, 118}});
    const Array<uint8_t, 2> patchImage = clone(clip(image, cut));
    const CorrelationPatch patch(patchImage);
    const auto view = clip(image, IndexRange<2>({{20, 180}, {40, 280}}));
    const Affine<float, 2> identity(Matrix<float, 2, 2>::Identity(), Vector<float, 2>::Zero());
    const auto here = warpCorrelationSums(patch, view, identity);
    REQUIRE(here.has_value());
    CHECK(here->zncc() > 0.99999);
    CHECK(std::abs(here->zncc() - referenceSums(patchImage, view, identity).zncc()) < 1e-4);
    const Affine<float, 2> elsewhere(Matrix<float, 2, 2>::Identity(), Vector<float, 2>(37.5f, -21.25f));
    const auto there = warpCorrelationSums(patch, view, elsewhere);
    REQUIRE(there.has_value());
    CHECK(there->zncc() < 0.9);
  }

  TEST_CASE("warpCorrelationSums declines patches that fall outside the image")
  {
    const auto image = texturedImage(IndexRange<2>({{0, 99}, {0, 99}}), 9);
    const CorrelationPatch patch(texturedImage(IndexRange<2>({{-9, 9}, {-9, 9}}), 10));
    auto shift = [](float r, float c) { return Affine<float, 2>(Matrix<float, 2, 2>::Identity(), Vector<float, 2>(r, c)); };
    // Inside, touching the first row and column, and a little short of the last ones.
    CHECK(warpCorrelationSums(patch, image, shift(9.0f, 9.0f)).has_value());
    CHECK(warpCorrelationSums(patch, image, shift(89.9f, 89.9f)).has_value());
    // Partly outside: the caller falls back to warp().
    CHECK_FALSE(warpCorrelationSums(patch, image, shift(8.5f, 50.0f)).has_value());
    CHECK_FALSE(warpCorrelationSums(patch, image, shift(50.0f, 90.0f)).has_value());
    // A projection whose line at infinity crosses the patch.
    Matrix<float, 3, 3> m = Matrix<float, 3, 3>::Identity();
    m(2, 0) = 0.2f;
    m(0, 2) = 50.0f;
    m(1, 2) = 50.0f;
    CHECK_FALSE(warpCorrelationSums(patch, image, Projection<float, 2>(m)).has_value());
    // Images too small to interpolate in, and an empty patch.
    const CorrelationPatch one(texturedImage(IndexRange<2>({{0, 0}, {0, 0}}), 2));
    CHECK_FALSE(warpCorrelationSums(one, texturedImage(IndexRange<2>({{0, 0}, {0, 5}}), 2), shift(0, 1)).has_value());
    const auto none = warpCorrelationSums(CorrelationPatch(Array<uint8_t, 2>()), image, shift(5, 5));
    REQUIRE(none.has_value());
    CHECK(none->n == 0);
    CHECK(none->zncc() == 0);
  }

}// namespace Ravl2
