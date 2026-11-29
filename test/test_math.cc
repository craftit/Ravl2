
#include <catch2/catch_test_macros.hpp>
#include <fmt/std.h>
#include <spdlog/spdlog.h>

#include "Ravl2/Math.hh"
#include "Ravl2/Math/MeanVariance.hh"
#include "Ravl2/Math/FastFourierTransform.hh"
#include "Ravl2/Math/Sums1d2.hh"
#include "Ravl2/Math/PrimeFactors.hh"
#include "Ravl2/Math/SobolSequence.hh"
#include "Ravl2/Math/LeastSquares.hh"
#include <array>
#include <complex>
#include <span>
#include <vector>

namespace Ravl2
{
  TEST_CASE("MeanVariance")
  {
    using RealT = double;

    // Do some simple tests...
    MeanVariance<RealT> mvo;
    MeanVariance<RealT> mv1(1,2,3);
    CHECK(mv1.variance() == 3);
    CHECK(mv1.mean() == 2);
    CHECK(mv1.count() == 1);
    MeanVariance<RealT> mv2(2,2,3);
    mvo = mv1;
    mv1 += mv2;
    CHECK(mv1.count() == 3);
    // The mean and variance should be the same.
    CHECK(isNearZero(mv1.mean() - mvo.mean()));
    CHECK(isNearZero(mv1.variance() - mvo.variance()));
    mv1 -= mv2;
    CHECK(mv1.count() == 1);
    // The mean and variance should be the same.
    CHECK(isNearZero(mv1.mean() - mvo.mean(),1e-6));
    CHECK(isNearZero(mv1.variance() - mvo.variance()));
    //cerr << mv1 << "\n";

    std::vector<RealT> data(11);
    RealT var = 0;
    for(unsigned i = 0;i < 11;i++) {
      var +=sqr(RealT(i) - 5);
      data[i] = RealT(i);
    }
    MeanVariance<RealT> mv3 = computeMeanVariance(data, SampleStatisticsT::SAMPLE);
    CHECK(isNearZero(mv3.mean() - 5));
    CHECK(isNearZero(mv3.variance() - (var/10)));

  }

  TEST_CASE("MathFuncs")
  {
    using RealT = double;

    CHECK(isNearZero(deg2rad(180.0) - std::numbers::pi_v<RealT>));
    CHECK(isNearZero(rad2deg(std::numbers::pi_v<RealT>) - 180.0));
    CHECK(isNearZero(sign(1.0) - 1.0));
    CHECK(isNearZero(sign(-1.0) + 1.0));
    CHECK(isNearZero(sqr(2.0) - 4.0));
    CHECK(isPow2(2));
    CHECK_FALSE(isPow2(5));
    CHECK(isPow2(8));
    CHECK_FALSE(isPow2(9));
    CHECK(isPow2(16));
  }

  TEST_CASE("Sums1_2")
  {
    using RealT = double;

    {
      auto sum = Sums1d2C<RealT>::fromMeanVariance(10,5.0,2.0,SampleStatisticsT::POPULATION);
      CHECK(isNearZero(sum.mean()-5));
      CHECK(isNearZero(sum.variance(SampleStatisticsT::POPULATION)-2));
    }


    {
      // Check sums work ok.
      Sums1d2C<RealT> sum;
      MeanVariance<RealT> mvinc;
      MeanVariance<RealT> mva;
      MeanVariance<RealT> mvb;
      std::vector<RealT> data;
      for(int i = 0;i < 11;i++) {
        RealT val = sqr(RealT(i)) - 10;
        sum += val;
        mvinc += val;
        if(i % 2) {
          mva += val;
        } else {
          mvb += val;
        }
        data.push_back(val);

        MeanVariance<RealT> added = mva;
        added += mvb;
        MeanVariance<RealT> comp = computeMeanVariance(data,SampleStatisticsT::POPULATION);
#if 0
        SPDLOG_INFO("Val:{} Sum: {} {}  added:{} {}  inc:{} {} comp:{} {}",
            val,
            sum.mean(),
            sum.variance(false),
            added.mean(),
            added.variance(),
            mvinc.mean(),
            mvinc.variance(),
            comp.mean(),
            comp.variance()
            );
#endif

        CHECK(isNearZero(sum.mean()-added.mean(),1e-6));
        CHECK(isNearZero(sum.variance(SampleStatisticsT::POPULATION)-added.variance(),1e-6));
        CHECK(isNearZero(sum.mean()-mvinc.mean(),1e-6));
        CHECK(isNearZero(sum.variance(SampleStatisticsT::POPULATION)-mvinc.variance(),1e-6));
        CHECK(isNearZero(sum.mean()-comp.mean(),1e-6));
        CHECK(isNearZero(sum.variance(SampleStatisticsT::POPULATION)-comp.variance(),1e-6));

      }
    }
  }

  TEST_CASE("FastFourierTransform")
  {
    using RealT = float;
    size_t arraySize = 10;

    std::vector<RealT> data(arraySize);
    std::vector<std::complex<RealT>> cdata(data.size());
    for(unsigned i = 0;i < data.size();i++) {
      data[i] = RealT(i);
      cdata[i] = std::complex<RealT>(RealT(i),0);
    }

    std::vector<std::complex<RealT>> result1(data.size(),std::complex<RealT>(-1,0));
    fastFourierTransform(std::span(result1), std::span<const RealT>(data));

    std::vector<std::complex<RealT>> result2(data.size(),std::complex<RealT>(-1,0));
    fastFourierTransform(std::span(result2), std::span<const std::complex<RealT>>(cdata));

    // Check the results are the same from the real and complex FFT.
    for(unsigned i = 0;i < data.size();i++) {
      CHECK(isNearZero(result1[i].real() - result2[i].real() ));
      CHECK(isNearZero(result1[i].imag() - result2[i].imag() ));
    }


    // Check the inverse FFT returns the original data.
    std::vector<std::complex<RealT>> result3(data.size(),std::complex<RealT>(-1,0));
    inverseFastFourierTransform(std::span(result3), std::span<const std::complex<RealT>>(result1));
    for(unsigned i = 0;i < data.size();i++) {
      CHECK(isNearZero(result3[i].real() - data[i],1e-5f));
      CHECK(isNearZero(result3[i].imag(),1e-5f));
    }

    // Check the real inverse FFT is the same as the complex inverse FFT.
    std::fill(result1.begin(),result1.end(),std::complex<RealT>(0,0));
    inverseFastFourierTransform(std::span(result1), std::span<const std::complex<RealT>>(cdata));
    std::fill(result2.begin(),result2.end(),std::complex<RealT>(0,0));
    inverseFastFourierTransform(std::span(result2), std::span<const RealT>(data));
    for(unsigned i = 0;i < data.size();i++) {
      CHECK(isNearZero(result2[i].real() - result1[i].real()));
      CHECK(isNearZero(result2[i].imag() - result1[i].imag()));
    }
  }

  TEST_CASE("MeanVariance merge and remove groups with different means")
  {
    // {0,0} merged with {2,2}: mean 1, population variance 1. The mean term used to be unsquared.
    MeanVariance<double> a(2, 0.0, 0.0);
    MeanVariance<double> b(2, 2.0, 0.0);
    MeanVariance<double> ab = a;
    ab += b;
    CHECK(isNearZero(ab.mean() - 1.0));
    CHECK(isNearZero(ab.variance() - 1.0));
    MeanVariance<double> ba = b;
    ba += a;
    CHECK(isNearZero(ba.variance() - 1.0));

    // Removing b again gives back a.
    ab -= b;
    CHECK(ab.count() == 2);
    CHECK(isNearZero(ab.mean()));
    CHECK(isNearZero(ab.variance()));
  }

  TEST_CASE("Sums1d2 subtraction reduces the count")
  {
    Sums1d2C<double> all;
    for(double v : {1.0, 2.0, 3.0})
      all += v;
    Sums1d2C<double> three;
    three += 3.0;
    all -= three;
    CHECK(all.size() == 2);
    CHECK(isNearZero(all.mean() - 1.5));
  }

  TEST_CASE("FFT of length 1 and prime factors of small sizes")
  {
    std::vector<float> data {3.0f};
    std::vector<std::complex<float>> result(1);
    // Used to hang in pfac().
    fastFourierTransform(std::span(result), std::span<const float>(data));
    CHECK(result[0] == std::complex<float>(3.0f, 0.0f));

    std::array<int, 32> kk {};
    CHECK(pfac(size_t(1), kk.data(), 'o') == 1);
    CHECK(kk[0] == 0);
    CHECK(pfac(size_t(12), kk.data(), 'o') == 12);
    CHECK(kk[0] == 3);// 2 * 2 * 3
  }
  TEST_CASE("FFT of any length matches a direct DFT, forward scaled by 1/n")
  {
    using RealT = double;
    // 2063 is a prime above the old factor table's 2053; 2 * 2063 mixes factors.
    for(size_t n : {size_t(7), size_t(2063), size_t(2 * 2063)}) {
      std::vector<RealT> data(n);
      for(size_t i = 0; i < n; ++i)
        data[i] = std::sin(RealT(i) * 0.37) + RealT(i % 5);
      std::vector<std::complex<RealT>> result(n);
      fastFourierTransform(std::span(result), std::span<const RealT>(data));
      for(size_t k : {size_t(0), size_t(1), n / 3, n - 1}) {
        std::complex<RealT> expected(0, 0);
        for(size_t j = 0; j < n; ++j)
          expected += data[j] * std::polar(RealT(1), -2 * std::numbers::pi * RealT(j) * RealT(k) / RealT(n));
        expected /= RealT(n);
        CHECK(std::abs(result[k] - expected) < 1e-9);
      }
      std::vector<std::complex<RealT>> back(n);
      inverseFastFourierTransform(std::span(back), std::span<const std::complex<RealT>>(result));
      for(size_t j = 0; j < n; j += 97)
        CHECK(std::abs(back[j].real() - data[j]) < 1e-9);
    }
    std::array<int, 32> kk {};
    CHECK(pfac(size_t(2063), kk.data(), 'o') == 2063);
    CHECK(kk[0] == 1);
  }

  TEST_CASE("computeMeanVariance is accurate with a large mean")
  {
    // The one-pass sum-of-squares formula loses every significant digit here (and can go negative in float).
    std::vector<float> data;
    for(int i = 0; i < 1000; ++i)
      data.push_back(1e6f + float(i % 3));// variance of {0,1,2} repeated: 2/3 (population)
    auto mv = computeMeanVariance(data, SampleStatisticsT::POPULATION);
    CHECK(std::abs(mv.mean() - (1e6f + 0.999f)) < 0.05f);
    CHECK(std::abs(mv.variance() - 2.0f / 3.0f) < 0.01f);
  }

  TEST_CASE("SobolSequence for double and float stays below 1")
  {
    // The old default of sizeof(RealT)*8 - 2 bits shifted past 32 bits for double (undefined behaviour) and
    // let float coordinates round up to 1.0.
    SobolSequence<double, 2> seqD;
    SobolSequence<float, 3> seqF;
    for(int i = 0; i < 1000 && seqD.valid() && seqF.valid(); ++i, ++seqD, ++seqF) {
      for(int d = 0; d < 2; ++d) {
        CHECK(seqD.data()[d] >= 0.0);
        CHECK(seqD.data()[d] < 1.0);
      }
      for(int d = 0; d < 3; ++d)
        CHECK(seqF.data()[d] < 1.0f);
    }
    // First points of the 2-D Sobol sequence (Numerical Recipes' Gray-code order): (0.5,0.5), (0.25,0.75).
    SobolSequence<double, 2> seq;
    CHECK(seq.data()[0] == 0.5);
    CHECK(seq.data()[1] == 0.5);
    ++seq;
    CHECK(seq.data()[0] == 0.25);
    CHECK(seq.data()[1] == 0.75);
  }

  TEST_CASE("leastSquaresQR and leastSquaresFixedRank")
  {
    using RealT = double;
    // Fit y = 2 + 3x exactly.
    MatrixT<RealT> A(4, 2);
    VectorT<RealT> b(4);
    for(int i = 0; i < 4; ++i) {
      A(i, 0) = 1;
      A(i, 1) = RealT(i);
      b[i] = 2 + 3 * RealT(i);
    }
    RealT residual = -1;
    auto x = leastSquaresQR(A, b, residual);
    REQUIRE(x.has_value());
    CHECK(std::abs((*x)[0] - 2) < 1e-12);
    CHECK(std::abs((*x)[1] - 3) < 1e-12);
    CHECK(residual < 1e-20);

    // Rank deficient: two identical columns.
    MatrixT<RealT> D(4, 2);
    D.col(0) = A.col(1);
    D.col(1) = A.col(1);
    CHECK_FALSE(leastSquaresQR(D, b).has_value());
    // Restricted to rank 1, the minimum-norm solution splits the weight between the two columns.
    auto y = leastSquaresFixedRank(D, VectorT<RealT>(A.col(1) * 4), 1);
    REQUIRE(y.has_value());
    CHECK(std::abs((*y)[0] - 2) < 1e-12);
    CHECK(std::abs((*y)[1] - 2) < 1e-12);
    CHECK_FALSE(leastSquaresFixedRank(D, b, 2).has_value());
  }

}
