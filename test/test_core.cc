/*
 * testRavl2Core.cc
 *
 *  Created on: Dec 8, 2013
 *      Author: charlesgalambos
 */

#include <random>
#include <vector>
#include "Ravl2/Catch2checks.hh"
#include <cereal/archives/json.hpp>
#include <spdlog/spdlog.h>

#include "Ravl2/Math.hh"
#include "Ravl2/Index.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/ArrayIterZip.hh"
#include "Ravl2/ScanWindow.hh"
#include "Ravl2/Resource.hh"

namespace Ravl2
{
  TEST_CASE("Math")
  {
    // Same as std::floor, whichever way it's done on this machine.
    for(float x : {0.0f, -0.0f, 0.25f, 1.0f, 7.999f, -0.25f, -1.0f, -1.5f, -1e-9f, 1279.5f, -2000.125f}) {
      CAPTURE(x);
      CHECK(floorAndFraction(x).whole == int(std::floor(x)));
      CHECK(floorAndFraction(x).fraction == x - std::floor(x));
      CHECK(floorAndFraction(double(x)).whole == int(std::floor(double(x))));
    }
    CHECK(floorAndFraction(-3).whole == -3);
    CHECK(floorAndFraction(-3).fraction == 0.0);

    // intRound is std::lrint (ties to even), inline: ties, the edges of the inline range, beyond it, and random.
    for(float x : {0.0f, -0.0f, 0.5f, 1.5f, 2.5f, -0.5f, -1.5f, -2.5f, 0.49999997f, 254.5f, 255.5f, 8388607.5f, -8388607.5f,
                   8388608.0f, -8388608.0f, 16777217.0f, 4194303.5f, 1e9f, -1e9f}) {
      CAPTURE(x);
      CHECK(intRound<float, long>(x) == std::lrint(x));
      CHECK(intRound<double, long>(double(x)) == std::lrint(double(x)));
    }
    {
      std::mt19937 rng(11);
      std::uniform_real_distribution<float> small(-300.0f, 300.0f);
      std::uniform_real_distribution<double> wide(-1e7, 1e7);
      for(int i = 0; i < 100000; ++i) {
        const float x = small(rng);
        const double y = wide(rng);
        if(intRound(x) != int(std::lrint(x)) || intRound(y) != int(std::lrint(y))) {
          FAIL("intRound differs from lrint at " << x << " or " << y);
        }
      }
    }

    // Check the intFloor
    CHECK_EQ(Ravl2::intFloor(1.0),1);
    CHECK_EQ(Ravl2::intFloor(0.1),0);
    CHECK_EQ(Ravl2::intFloor(0.9),0);
    CHECK_EQ(Ravl2::intFloor(-0.1),-1);
    CHECK_EQ(Ravl2::intFloor(0.0),0);
    CHECK_EQ(Ravl2::intFloor(-0.0),0);
    CHECK_EQ(Ravl2::intFloor(-1.0),-1);
    CHECK_EQ(Ravl2::intFloor(-2.0),-2);

    // Check the intRound
    CHECK_EQ(Ravl2::intRound(0.1),0);
    CHECK_EQ(Ravl2::intRound(0.9),1);
    CHECK_EQ(Ravl2::intRound(-0.1),0);
    CHECK_EQ(Ravl2::intRound(0.0),0);
    CHECK_EQ(Ravl2::intRound(-0.0),0);
    CHECK_EQ(Ravl2::intRound(-0.9),-1);

    // Check the sign
    CHECK_EQ(Ravl2::sign(1),1);
    CHECK_EQ(Ravl2::sign(0),0);
    CHECK_EQ(Ravl2::sign(-1),-1);
    CHECK_EQ(Ravl2::sign(0.1),1);
    CHECK_EQ(Ravl2::sign(-0.1),-1);
    CHECK_EQ(Ravl2::sign(0.0),0);
  }


  TEST_CASE("Array")
  {
    SECTION("Array 1d")
    {
      // Test creation of 1 dimensional array.

      Ravl2::IndexRange<1> aRange(0,9);
      Ravl2::Array<int,1> val(aRange);

      int c = 0;
      for(auto a : aRange) {
        val[a] = c++;
      }

      c = 0;
      for(auto a : aRange) {
        CHECK_EQ(val[a],c++);
      }

      c = 0;
      for(int i = aRange.min();i <= aRange.max();i++) {
        CHECK_EQ(val[i],c++);
      }

      CHECK(c == 10);

      // Check bracket access
      CHECK(val(0) == 0);

    }

    SECTION("Array<int,1> Cereal. ")
    {
      Ravl2::Array<int,1> array1(Ravl2::IndexRange<1>(0,4));
      for(auto a : array1.range()) {
        array1[a] = a;
      }

      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(array1);
      }
      //SPDLOG_INFO("Array<int,1>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Ravl2::Array<int,1> array2;
        iarchive(array2);
        CHECK(array1.range() == array2.range());
      }
    }


    SECTION("Array 2d")
    {
      Ravl2::IndexRange<2> aRange {10,11};

      // Create a 2-dimensional array of objects.
      Ravl2::Array<int,2> val(aRange);

      // Write some data
      int c = 0;
      for(auto a : aRange) {
        val[a] = c++;
      }

      // Check what we wrote is still there.
      c = 0;
      for(auto a : aRange) {
        CHECK_EQ(val[a],c++);
      }

      // Index dimensions individually
      c = 0;
      for(auto i : aRange[0]) {
        for(auto j : aRange[1]) {
          CHECK_EQ(val[i][j],c++);
        }
      }

      // Using plain c style indexing.
      c = 0;
      for(int i = aRange[0].min();i <= aRange[0].max();i++) {
        for(int j = aRange[1].min();j <= aRange[1].max();j++) {
          CHECK_EQ(val[i][j],c++);
        }
      }
      CHECK_EQ(c,110);

      // Check bracket access
      CHECK(val[0][0] == 0);
      CHECK(val(0,0) == 0);
    }

    SECTION("Array 3d")
    {
      // Test creation of 3-dimensional array.

      Ravl2::IndexRange<3> aRange {10,11,12};
      Ravl2::Array<int,3> val(aRange);

      // Write some data
      int c = 0;
      for(auto a : aRange) {
        val[a] = c++;
      }

      // Check what we wrote is still there.
      c = 0;
      for(auto a : aRange) {
        CHECK_EQ(val[a],c++);
      }

      // Index dimensions individually
      c = 0;
      for(auto i : aRange[0]) {
        for(auto j : aRange[1]) {
          for(auto k : aRange[2]) {
            CHECK_EQ(val[i][j][k],c++);
          }
        }
      }

      // Using plain c style indexing.
      c = 0;
      for(int i = aRange[0].min();i <= aRange[0].max();i++) {
        for(int j = aRange[1].min();j <= aRange[1].max();j++) {
          for(int k = aRange[2].min();k <= aRange[2].max();k++) {
            CHECK_EQ(val[i][j][k],c++);
          }
        }
      }

      CHECK_EQ(c,1320);
    }

    SECTION("Array 3d Partial index")
    {
      Ravl2::IndexRange<3> aRange {10,11,12};
      Ravl2::Array<int,3> val(aRange);

      int i = 0;
      for(auto a : aRange) {
        val[a] = i++;
      }

      Ravl2::Index<2> idx = {0,0};
      CHECK(val[idx][0] == 0);
      CHECK(val[0][idx] == 0);
      CHECK(val[idx][1] == 1);
      CHECK(val[idx][2] == 2);
      CHECK(val[idx].range().size() == 12);
      CHECK(val[Ravl2::toIndex(1,2)][3] == val[1][2][3]);
      CHECK(val[1][Ravl2::toIndex(2,3)] == val[1][2][3]);

      // Check const access

      const Ravl2::Array<int,3> &cval = val;
      CHECK(cval[idx][0] == 0);
      CHECK(cval[0][idx] == 0);
      Ravl2::Index<2> idx2 = {0,1};
      CHECK(cval[0][idx2] == 1);
      CHECK(cval[0][Ravl2::toIndex(0,3)] == 3);
      CHECK(cval[Ravl2::toIndex(1,2)][3] == cval[1][2][3]);
      CHECK(cval[1][Ravl2::toIndex(2,3)] == cval[1][2][3]);
    }
    SECTION("Array Access Assignment")
    {
      Ravl2::IndexRange<3> aRange {10,11,3};
      Ravl2::Array<int,3> val(aRange);
      int i = 0;
      for(auto a : aRange) {
        val[a] = i++;
      }

      Ravl2::Array<int,3> val2(aRange, 0);
      auto dest = val[0][0];
      std::copy(dest.begin(),dest.end(),val2[0][1].begin());
      //! Copy data from another array

      CHECK(val2[0][1][0] == val[0][0][0]);
      CHECK(val2[0][1][1] == val[0][0][1]);
      CHECK(val2[0][1][2] == val[0][0][2]);
    }


    SECTION("Conversion from a vector")
    {
      // Test conversion from a c++ vector

      std::vector<int> acvec {1,2,3};
      Ravl2::Array<int,1> anAccess(acvec);

      CHECK(anAccess.range().min() == 0);
      CHECK(anAccess.range().max() == 2);
      CHECK(anAccess.range().size() == 3);

      CHECK_EQ(anAccess[0],1);
      CHECK_EQ(anAccess[1],2);
      CHECK_EQ(anAccess[2],3);
    }

    SECTION("Move from a vector")
    {
      // Test move from a c++ vector

      std::vector<int> acvec {1,2,3};
      Ravl2::Array<int,1> anAccess(std::move(acvec));

      CHECK(anAccess.range().min() == 0);
      CHECK(anAccess.range().max() == 2);
      CHECK_EQ(anAccess.range().size(),3);
      CHECK_EQ(anAccess[0],1);
      CHECK_EQ(anAccess[1],2);
      CHECK_EQ(anAccess[2],3);
    }

    SECTION("Array<int,2> Cereal. ")
    {
      Ravl2::Array<int,2> array1(Ravl2::IndexRange<2>({{0,4},{1,6}}));
      int count = 0;
      for(auto &a : array1) {
        a = count++;
      }

      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(array1);
      }
      //SPDLOG_INFO("Array<int,2>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Ravl2::Array<int,2> array2;
        iarchive(array2);
        CHECK(array1.range() == array2.range());
      }
    }
  }

  TEST_CASE("ArrayIter1")
  {
    Ravl2::Array<int,1> val(Ravl2::IndexRange<1>(0,9));
    int sum = 0;
    for(auto a : val.range()) {
      val[a] = a;
      sum += val[a];
    }
    CHECK_EQ(sum,45);
    sum = 0;
    for(auto a : val) {
      sum += a;
    }
    CHECK_EQ(sum,45);
  }

  TEST_CASE("ArrayAccessIter1")
  {
    Ravl2::Array<int,1> val(Ravl2::IndexRange<1>(0,9));
    Ravl2::ArrayAccess<int,1> view(val);
    int sum = 0;
    for(auto a : view.range()) {
      val[a] = a;
      sum += val[a];
    }
    CHECK_EQ(sum,45);
    sum = 0;
    for(auto a : view) {
      sum += a;
    }
    CHECK_EQ(sum,45);
  }

  TEST_CASE("clip")
  {
    Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({10, 10}));

    for(auto a: val.range()) {
      val[a] = a[0] * 10 + a[1];
    }

    IndexRange<2> subRange = val.range().shrink(1);

    auto unsafeClipped = clipUnsafe(val, subRange);
    int count = 0;
    int sum = 0;
    for(auto a : unsafeClipped) {
      count++;
      sum += a;
    }

    auto safe = clip(val, subRange);
    int count2 = 0;
    int sum2 = 0;
    for(auto a : safe) {
      count2++;
      sum2 += a;
    }

    CHECK_EQ(count, count2);
    CHECK_EQ(sum, sum2);
  }


  TEST_CASE("ArrayIter2")
  {
    SECTION("1x2")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({1, 2}));
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
      }

      auto iter = val.begin();
      auto end = val.end();
      ASSERT_EQ(iter, iter);
      ASSERT_NE(iter, end);
      CHECK_EQ(*iter, 0);
      CHECK(iter.valid());
      CHECK_EQ(iter.index(), Ravl2::Index<2>({0, 0}));
      ++iter;
      ASSERT_EQ(iter, iter);
      ASSERT_NE(iter, end);
      CHECK_EQ(*iter, 1);
      CHECK(iter.valid());
      CHECK_EQ(iter.index(), Ravl2::Index<2>({0, 1}));
      ++iter;
      CHECK_EQ(iter, end);
      CHECK_FALSE(iter.valid());
    }

    SECTION("2x1")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({2, 1}));
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
      }

      auto iter = val.begin();
      auto end = val.end();
      CHECK_EQ(iter, iter);
      ASSERT_NE(iter, end);
      CHECK_EQ(*iter, 0);
      CHECK(iter.valid());
      CHECK_EQ(iter.index(), Ravl2::Index<2>({0, 0}));
      ++iter;
      CHECK_EQ(iter, iter);
      ASSERT_NE(iter, end);
      CHECK_EQ(*iter, 1);
      CHECK(iter.valid());
      CHECK_EQ(iter.index(), Ravl2::Index<2>({1, 0}));
      ++iter;
      CHECK_EQ(iter, iter);
      CHECK_EQ(iter, end);
      CHECK_FALSE(iter.valid());
    }

    SECTION("1x1")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({1, 1}));
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
      }

      auto iter = val.begin();
      auto end = val.end();
      CHECK_EQ(iter, iter);
      ASSERT_NE(iter, end);
      CHECK_EQ(*iter, 0);
      CHECK(iter.valid());
      CHECK_EQ(iter.index(), Ravl2::Index<2>({0, 0}));
      ++iter;
      CHECK_EQ(iter, end);
      CHECK_FALSE(iter.valid());
    }
    SECTION("2x2")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({2, 2}));
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
      }

      auto iter = val.begin();
      auto end = val.end();
      for(int i = 0;i < 4;i++)
      {
        CHECK_EQ(iter, iter);
        ASSERT_NE(iter, end);
        CHECK_EQ(*iter, i);
        CHECK(iter.valid());
        ++iter;
      }
      CHECK_EQ(iter, end);
      CHECK(!iter.valid());
    }

    SECTION("NxM")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({10, 20}));
      int sum = 0;
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
        sum += val[a];
      }

      auto iter = val.begin();
      CHECK_EQ(*iter, 0);
      CHECK_EQ(iter, iter);

      auto iterEnd = val.end();
      ASSERT_NE(iter, iterEnd);

      ++iter;
      CHECK_EQ(*iter, 1);
      ASSERT_NE(iter, iterEnd);
      CHECK_EQ(sum, 19900);
      sum = 0;
      for (auto a: val) {
        sum += a;
      }
      CHECK_EQ(sum, 19900);
    }

    SECTION("Relative Access")
    {
      Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({5, 7}));
      int at = 0;
      for (auto a: val.range()) {
        val[a] = at++;
      }
      Ravl2::IndexRange<2> win = val.range().shrink(1);
      for(auto it = clipUnsafe(val,win).begin();it.valid();++it)
      {
        CHECK(it(0,0) == *it);
        CHECK(it(0,-1) == (*it)-1);
        CHECK(it(0,1) == (*it)+1);
        CHECK(it(-1,0) == (*it)-7);
        CHECK(it(1,0) == (*it)+7);
      }

    }
  }

  TEST_CASE("ArrayIter2Offset")
  {
    Ravl2::Array<int, 2> kernel(Ravl2::IndexRange<2>(Ravl2::IndexRange<1>(1,2),Ravl2::IndexRange<1>(3,5)));
    int at = 0;
    for(auto a: kernel.range())
    {
      //SPDLOG_INFO("Buffer: At {} = {}  @ {} ", a, at, (void *) &kernel[a]);
      kernel[a] = at++;
    }

    //SPDLOG_INFO("Strides: {} {} ", kernel.strides()[0], kernel.strides()[1]);

    at = 0;
    for(int i = 0;i < 6;i++,at++)
    {
      auto x = kernel.buffer().get()[i];
      //SPDLOG_INFO("Buffer: {} ", x);
      CHECK_EQ(x,at);
    }

    auto it = kernel.begin();
    auto end = kernel.end();
    for(int i = 0;i < 6;++i)
    {
      //SPDLOG_INFO("Data: {} {} @ {} ", i, *it, (void *) &(*it));
      CHECK_EQ(*it,i);
      ASSERT_NE(it,end);
      CHECK(it.valid());
      ++it;
    }
    CHECK(!it.valid());
    CHECK_EQ(it,end);
  }

  TEST_CASE("ArrayIter3")
  {
    // Check 2x3x4 case
    {
      Ravl2::Array<int, 3> val(Ravl2::IndexRange<3>({2, 3, 4}));
      int at = 0;
      for(auto a : val.range())
      {
        val[a] = at++;
      }

      auto iter = val.begin();
      auto end = val.end();
      auto count = val.range().area();
      CHECK_EQ(count, 2 * 3 * 4);
      for(int i = 0; i < count; i++)
      {
        CHECK_EQ(iter, iter);
        ASSERT_NE(iter, end);
        CHECK_EQ(*iter, i);
        CHECK(iter.valid());
        ++iter;
      }
      CHECK_EQ(iter, end);
      CHECK_FALSE(iter.valid());
    }
  }


  TEST_CASE("ArrayIter2View")
  {
    Ravl2::Array<int, 2> matrix(Ravl2::IndexRange<2>({4, 4}));
    int at = 0;
    for(auto a : matrix.range())
    {
      //SPDLOG_INFO("Matrix: At {} = {}  @ {} ", a, at, (void *) &matrix[a]);
      matrix[a] = at++;
    }
    //SPDLOG_INFO("Strides: {} {} ", matrix.strides()[0], matrix.strides()[1]);

    Ravl2::IndexRange<2> win({2, 2});
    auto view = clipUnsafe(matrix,win);
    //auto view = matrix.view(win);

    int targetSum = 0;
    for(auto a : view.range())
    {
      targetSum += matrix[a];
    }

    auto it = view.begin();
    auto end = view.end();
    //SPDLOG_INFO("Window range: {}  Win:{} ", view.range(),win);
    CHECK_EQ(view.range(), win);
    auto area = win.area();
    for(int i = 0;i < area;++i)
    {
      CHECK(it.valid());
      ASSERT_NE(it,end);
      //SPDLOG_INFO("Data: {} {} @ {} ", i, *it, (void *) &(*it));
      ++it;
    }
    CHECK_FALSE(it.valid());
    CHECK_EQ(it,end);

    int sum = 0;
    for(auto a : view)
    {
      sum += a;
    }
    CHECK_EQ(sum, targetSum);
  }

  TEST_CASE("ShiftView")
  {
    Ravl2::Array<int, 2> matrix(Ravl2::IndexRange<2>({5, 5}));
    int at = 0;
    for(auto a : matrix.range())
    {
      matrix[a] = at++;
    }
    Ravl2::Array<int, 2> kernel(Ravl2::IndexRange<2>({3, 3}));
    at = 0;
    int sumKernel = 0;
    for(auto a : kernel.range())
    {
      sumKernel += at;
      kernel[a] = at++;
    }

    Ravl2::IndexRange<2> scanRange = matrix.range().shrink(kernel.range());
    for(auto si : scanRange)
    {
      Ravl2::IndexRange<2> rng = kernel.range() + si;
      auto view = clipUnsafe(matrix,rng);
      //auto view = matrix.view(rng);

      int sum1 = 0;
      int sum2 = 0;
      for(auto it = Ravl2::ArrayIterZipN<2, int, int>(kernel, view); it.valid(); ++it)
      {
        //SPDLOG_INFO("Data1: {} Data2: {}", it.data1(), it.data2());
        sum1 += it.data<0>();
        sum2 += it.data<1>();
      }
      CHECK_EQ(sum1,sumKernel);
      int sum3 = 0;
      for(auto a : view)
      {
        sum3 += a;
      }
      CHECK_EQ(sum2,sum3);
      //SPDLOG_INFO("\n");
    }
  }

  TEST_CASE("ZipN")
  {
    Array<int, 2> a({4, 4});
    Array<unsigned , 2> b({4, 4});
    int at = 0;
    for(auto ai : a.range())
    {
      a[ai] = at;
      b[ai] = unsigned (at++);
    }
    SECTION("Basic")
    {
      auto it = zip(a, b);
      int count = 0;
      CHECK(it.valid());
      CHECK(it.index<0>() == Index<2>({0, 0}));

      for(; it.valid(); ++it) {
        //SPDLOG_INFO("Data: {} {}  @ {} ", it.data<0>(), it.data<1>(),it.index<0>());
        CHECK(a.range().contains(it.index<0>()));
        CHECK(it.valid());
        CHECK_EQ(it.data<0>(), int(it.data<1>()));
        CHECK(count < 16);
        count++;
      }
      CHECK_EQ(count, 16);
    }
    SECTION("Relative")
    {
      auto win = a.range().shrink(1);
      auto it = zip(clipUnsafe(a,win),clipUnsafe(b,win));
      for(; it.valid(); ++it) {
        CHECK(it.iter<0>()(0,0) == it.data<0>());
        CHECK(it.at<0>(0,0) == it.data<0>());
        CHECK(it.at<1>(0,0) == it.data<1>());
        CHECK(it.at<1>(0,1) == it.data<1>()+1);
        CHECK(it.at<1>(0,-1) == it.data<1>()-1);
        CHECK(it.at<1>(1,0) == it.data<1>()+4);
        CHECK(it.at<1>(-1,0) == it.data<1>()-4);
      }

    }
  }


  TEST_CASE("ScanWindow2")
  {
    Ravl2::Array<int, 2> val(Ravl2::IndexRange<2>({11, 10}));
    int at = 0;
    for (auto a: val.range()) {
      val[a] = at++;
    }

    Ravl2::IndexRange<2> windowRange({2, 2});
    Ravl2::ScanWindow<int, 2> scan(val, windowRange);

    CHECK_EQ(scan.scanArea().area(), 9 * 10);

    std::ptrdiff_t count = 0;
    auto win = scan.window();
    CHECK_EQ(win.range().area(), 2 * 2);
    CHECK_EQ(win.range().size(0), 2);
    CHECK_EQ(win.range().size(1), 2);
    CHECK_EQ(win[0][0], 0);
    CHECK_EQ(win[0][1], 1);
    CHECK_EQ(win[1][0], 10);
    CHECK_EQ(win[1][1], 11);

    {
      int sum = 0;
      for (auto x: win)
        sum += x;
      CHECK_EQ(sum, (0 + 1 + 10 + 11));
    }

    count += win.range().area();
    ++scan;

    win = scan.window();
    CHECK_EQ(win.range().area(), 2 * 2);

    CHECK_EQ(win[0][0], 1);
    CHECK_EQ(win[0][1], 2);
    CHECK_EQ(win[1][0], 11);
    CHECK_EQ(win[1][1], 12);
    count += win.range().area();
    ++scan;

    // Keep going until the next row
    for(int i = 0;i < 7;i++)
    {
      win = scan.window();
      CHECK_EQ(win.range().area(), 2 * 2);
      count += win.range().area();
      ++scan;
    }

    // Check the window is on the next row
    win = scan.window();
    CHECK_EQ(win.range().area(), 2 * 2);
    CHECK_EQ(win[0][0], 10);
    CHECK_EQ(win[0][1], 11);
    CHECK_EQ(win[1][0], 20);
    CHECK_EQ(win[1][1], 21);

    {
      int sum = 0;
      for (auto x: win)
        sum += x;
      CHECK_EQ(sum, (10 + 11 + 20 + 21));
    }

    count += win.range().area();
    ++scan;

    while (scan.valid()) {
      auto window = scan.window();
      for (auto a: window.range()) {
        //std::cout << " " << window[a] << "\n";
        CHECK(window.range().contains(a));
        count++;
      }
      ++scan;
    }
    CHECK_EQ(count, 9 * 10 * 4);
  }

  TEST_CASE("ScanWindow1")
  {
    Ravl2::Array<int, 1> val(Ravl2::IndexRange<1>(0,9));
    int at = 0;

    for (auto a: val.range()) {
      val[a] = at++;
    }

    Ravl2::IndexRange<1> windowRange(0,1);
    //SPDLOG_INFO("Window range: {} -> {} ", windowRange.min(), windowRange.max());
    CHECK_EQ(windowRange.area(), 2);
    Ravl2::ScanWindow<int, 1> scan(val, windowRange);

    CHECK_EQ(scan.scanArea().area(), 9);

    int count = 0;
    auto win = scan.window();

    CHECK_EQ(win.range().area(), 2);
    CHECK_EQ(win[0], 0);
    CHECK_EQ(win[1], 1);
    count += win.range().area();
    CHECK(count > 0);
  }

  TEST_CASE("AnotherIterTest")
  {
    Ravl2::Array<int, 2> narray({4,4},1);
    Ravl2::IndexRange<2> nrng({{narray.range(0).min() + 1, narray.range(0).max()},
                        {narray.range(1).min() + 1, narray.range(1).max()}
                       }
                      );
    assert(!nrng.empty());
    auto subArray = clipUnsafe(narray, nrng);
    auto cit = subArray.begin();
    CHECK(cit.valid());
    auto area = nrng.area();
    for(int i = 0;i < area;i++)
    {
      CHECK(cit.valid());
      ++cit;
    }
    CHECK_FALSE(cit.valid());
  }


  TEST_CASE("Resources")
  {
    //SPDLOG_INFO("Dump:\n{}", Ravl2::dumpResourcePaths());

    // See if we can find a built in file
    std::string path = Ravl2::findFileResource("config","env.json");
    CHECK(!path.empty());
    //SPDLOG_INFO("Found env.json at {}", path);

    // Check we can find the default font
    std::string fontName = Ravl2::findFileResource("fonts","default8x16.psf");
    CHECK(!fontName.empty());


  }
}
