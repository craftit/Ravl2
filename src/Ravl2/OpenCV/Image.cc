//
// Created by charles on 24/07/24.
//

#include "Ravl2/OpenCV/Image.hh"
#include <cassert>
#include <fmt/format.h>
#include <opencv2/imgproc.hpp>

namespace Ravl2
{
  template cv::Mat toCvMat(const Array<uint8_t, 2> &m);
  template cv::Mat toCvMat(const Array<float, 2> &m);
  template cv::Mat toCvMat(const Array<double, 2> &m);
  template cv::Mat toCvMat(const Array<int8_t, 3> &m);
  template cv::Mat toCvMat(const Array<int16_t, 3> &m);
  template cv::Mat toCvMat(const Array<uint16_t, 3> &m);

  template Array<uint8_t, 2> toArray<uint8_t, 2>(const cv::Mat &m);
  template Array<float, 2> toArray<float, 2>(const cv::Mat &m);
  template Array<double, 2> toArray<double, 2>(const cv::Mat &m);
  template Array<int8_t, 3> toArray<int8_t, 3>(const cv::Mat &m);
  template Array<int16_t, 3> toArray<int16_t, 3>(const cv::Mat &m);
  template Array<uint16_t, 3> toArray<uint16_t, 3>(const cv::Mat &m);

  template ArrayView<uint8_t, 2> toArrayView<uint8_t, 2>(const cv::Mat &m);
  template ArrayView<float, 2> toArrayView<float, 2>(const cv::Mat &m);
  template ArrayView<double, 2> toArrayView<double, 2>(const cv::Mat &m);
  template ArrayView<int8_t, 3> toArrayView<int8_t, 3>(const cv::Mat &m);
  template ArrayView<uint16_t, 3> toArrayView<uint16_t, 3>(const cv::Mat &m);
  template ArrayView<int16_t, 3> toArrayView<int16_t, 3>(const cv::Mat &m);

  //! Make to Array for  Array<PixelBGR8, N>
  template <>
  Array<PixelBGR8, 2> toArray(const cv::Mat &m)
  {
    if(m.type() != CV_8UC3) {
      SPDLOG_INFO("m.type() = {}", m.type());
      throw std::runtime_error("fromCvMat: cv::Mat has wrong data type");
    }
    IndexRange<2> indexRange;
    std::array<std::ptrdiff_t, 2> strides {};
    for(unsigned i = 0; i < 2; ++i) {
      indexRange[i] = IndexRange<1>(0, m.size.p[i] - 1);
      strides[i] = std::ptrdiff_t(m.step[int(i)] / sizeof(PixelBGR8));
    }
    auto dataPtr = reinterpret_cast<PixelBGR8 *>(m.data);
    return Array<PixelBGR8, 2>(dataPtr, indexRange, strides,
                               std::shared_ptr<PixelBGR8[]>(dataPtr, [val = cv::Mat(m)]([[maybe_unused]] PixelBGR8 *delPtr) { assert(static_cast<void *>(delPtr) == val.data); }));
  }

  //! Make to Array for  Array<PixelBGRA8, N>
  template <>
  Array<PixelBGRA8, 2> toArray(const cv::Mat &m)
  {
    if(m.type() != CV_8UC4) {
      SPDLOG_INFO("m.type() = {}", m.type());
      throw std::runtime_error("fromCvMat: cv::Mat has wrong data type");
    }
    IndexRange<2> indexRange;
    std::array<std::ptrdiff_t, 2> strides {};
    for(unsigned i = 0; i < 2; ++i) {
      indexRange[i] = IndexRange<1>(0, m.size.p[i] - 1);
      strides[i] = std::ptrdiff_t(m.step[int(i)] / sizeof(PixelBGRA8));
    }
    auto dataPtr = reinterpret_cast<PixelBGRA8 *>(m.data);
    return Array<PixelBGRA8, 2>(dataPtr, indexRange, strides,
                               std::shared_ptr<PixelBGRA8[]>(dataPtr, [val = cv::Mat(m)]([[maybe_unused]] PixelBGRA8 *delPtr) { assert(static_cast<void *>(delPtr) == val.data); }));
  }


  template <>
  cv::Mat toCvMat(const Array<PixelBGR8, 2> &m)
  {
    const auto steps = detail::cvSteps(m);
    cv::Mat img(m.range(0).size(), m.range(1).size(), CV_8UC3, addressOfMin(m), steps[0]);
    detail::keepAlive(img, std::make_shared<const Array<PixelBGR8, 2>>(m));
    return img;
  }

  namespace
  {
    //! Allocator for cv::Mats that view a RAVL2 array: its UMatData holds the array, released with the last Mat.
    //! New data (create() on such a Mat) comes from OpenCV's standard allocator.
    class KeepAliveAllocator final : public cv::MatAllocator
    {
    public:
      cv::UMatData *allocate(int dims, const int *sizes, int type, void *data, size_t *step, cv::AccessFlag flags,
                             cv::UMatUsageFlags usageFlags) const override
      {
        return cv::Mat::getStdAllocator()->allocate(dims, sizes, type, data, step, flags, usageFlags);
      }

      bool allocate(cv::UMatData *data, cv::AccessFlag accessFlags, cv::UMatUsageFlags usageFlags) const override
      {
        return cv::Mat::getStdAllocator()->allocate(data, accessFlags, usageFlags);
      }

      void deallocate(cv::UMatData *u) const override
      {
        if(u == nullptr)
          return;
        delete static_cast<std::shared_ptr<const void> *>(u->userdata);
        u->userdata = nullptr;
        delete u;
      }
    };

    KeepAliveAllocator &keepAliveAllocator()
    {
      // Never destroyed: Mats may be released during static destruction.
      static auto *allocator = new KeepAliveAllocator();
      return *allocator;
    }
  }// namespace

  namespace detail
  {
    void keepAlive(cv::Mat &mat, std::shared_ptr<const void> owner)
    {
      if(mat.empty() || mat.u != nullptr || !owner)
        return;
      auto *u = new cv::UMatData(&keepAliveAllocator());
      u->data = u->origdata = mat.data;// a fresh view: data is datastart
      u->size = size_t(mat.dataend - mat.datastart);
      u->userdata = new std::shared_ptr<const void>(std::move(owner));
      u->refcount = 1;// this Mat's reference; copies add theirs, and the last release deallocates
      mat.u = u;
      mat.allocator = &keepAliveAllocator();
    }

    cv::Mat rgbToCvMat(const PixelRGB8 *data, int rows, int cols, size_t step)
    {
      // cv::Mat has no const constructor; the source is only read.
      const cv::Mat rgb(rows, cols, CV_8UC3, const_cast<void *>(static_cast<const void *>(data)), step);
      cv::Mat bgr;
      cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
      return bgr;
    }

    cv::Mat rgbaToCvMat(const PixelRGBA8 *data, int rows, int cols, size_t step)
    {
      const cv::Mat rgba(rows, cols, CV_8UC4, const_cast<void *>(static_cast<const void *>(data)), step);
      cv::Mat bgra;
      cv::cvtColor(rgba, bgra, cv::COLOR_RGBA2BGRA);
      return bgra;
    }
  }// namespace detail

  namespace
  {
    //! Convert 'm' with cvtColor into a new array of PixelT (whose layout matches 'cvType').
    template <typename PixelT>
    Array<PixelT, 2> convertedCopy(const cv::Mat &m, int cvType, int code)
    {
      if(m.dims != 2)
        throw std::runtime_error("toArray: cv::Mat must be 2-dimensional");
      Array<PixelT, 2> result({m.rows, m.cols});
      if(m.empty())
        return result;
      cv::Mat out(m.rows, m.cols, cvType, addressOfMin(result), detail::cvSteps(result)[0]);
      cv::cvtColor(m, out, code);
      // cvtColor writes into 'out' in place when its size and type already match.
      assert(out.data == reinterpret_cast<uchar *>(addressOfMin(result)));
      return result;
    }
  }// namespace

  template <>
  Array<PixelRGB8, 2> toArray(const cv::Mat &m)
  {
    switch(m.type()) {
      case CV_8UC3: return convertedCopy<PixelRGB8>(m, CV_8UC3, cv::COLOR_BGR2RGB);
      case CV_8UC1: return convertedCopy<PixelRGB8>(m, CV_8UC3, cv::COLOR_GRAY2RGB);
      default:
        throw std::runtime_error(fmt::format("toArray<PixelRGB8>: expected a BGR (CV_8UC3) or grey (CV_8UC1) cv::Mat, got type {}", m.type()));
    }
  }

  template <>
  Array<PixelRGBA8, 2> toArray(const cv::Mat &m)
  {
    if(m.type() != CV_8UC4)
      throw std::runtime_error(fmt::format("toArray<PixelRGBA8>: expected a BGRA (CV_8UC4) cv::Mat, got type {}", m.type()));
    return convertedCopy<PixelRGBA8>(m, CV_8UC4, cv::COLOR_BGRA2RGBA);
  }

}// namespace Ravl2