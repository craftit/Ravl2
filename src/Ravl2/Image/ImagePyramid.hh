//
// Created by charles galambos on 06/08/2024.
//

#pragma once

#include <cmath>
#include <stdexcept>
#include "Ravl2/Geometry/ScaleTranslate.hh"
#include "Ravl2/Image/WarpScale.hh"
#include "Ravl2/Image/SummedAreaTable.hh"
#include "Ravl2/Image/ImageExtend.hh"
#include "Ravl2/Array.hh"

namespace Ravl2
{

  //! A single level in an image pyramid.

  template <typename ImageT, typename TransformT = ScaleTranslate<float, 2>>
  class PyramidLevel
  {
  public:
    PyramidLevel() = default;

    //! The inverse of a level's transform. @throws std::invalid_argument if it isn't invertible (a zero scale).
    [[nodiscard]] static TransformT invertLevelTransform(const TransformT &org2level)
    {
      auto inv = inverse(org2level);
      if(!inv)
        throw std::invalid_argument("PyramidLevel: the level transform is not invertible");
      return *inv;
    }

    //! Create a pyramid level with a scale and an image.
    //! @param org2level Transform to map a point from the original image to the level image.
    //! @param img The scaled image.
    PyramidLevel(const ImageT &img, const TransformT &org2level)
        : mTransformTo(org2level),
          mTransformFrom(invertLevelTransform(org2level)),
          mImage(img)
    {}

    //! Transform mapping original (full-resolution) image coords → this pyramid level's coords.
    //! Pixel centres are at integer coordinates in both, so for a level built at scale s (image pixels per level
    //! pixel) by buildImagePyramid(), level = image / s + 0.5 (1/s - 1): image (i + 0.5) s - 0.5, the centre of
    //! the cells level pixel i averages, maps to i. E.g. at 2×, image 0.5 maps to level 0.
    [[nodiscard]] const auto &transformTo() const
    {
      return mTransformTo;
    }

    //! Transform mapping this pyramid level's coords → original (full-resolution) image coords.
    //! Inverse of transformTo(): image = s level + 0.5 (s - 1). E.g. at 2×, level 0 maps to image 0.5.
    [[nodiscard]] const auto &transformFrom() const
    {
      return mTransformFrom;
    }

    //! Access the image.
    //! @return The image.
    [[nodiscard]] const auto &image() const
    {
      return mImage;
    }

  private:
    TransformT mTransformTo;
    TransformT mTransformFrom;
    ImageT mImage;
  };

  //! @brief Image pyramid
  //! This assumes the image at each level is a scaled version of the original image.
  //! So any point in the original image can be mapped to a point in the level image.

  template <typename ImageT, typename TransformT = ScaleTranslate<float, 2>>
  class ImagePyramid
  {
  public:
    //! Default constructor.
    constexpr ImagePyramid() = default;

    //! Create a pyramid with a single level.
    //! @param level The level to add to the pyramid.
    constexpr explicit ImagePyramid(const PyramidLevel<ImageT, TransformT> &level)
    {
      addLevel(level);
    }

    //! Construct from a list of levels.
    //! @param levels The levels to add to the pyramid.
    constexpr explicit ImagePyramid(const std::vector<PyramidLevel<ImageT, TransformT>> &&levels)
        : mLevels(std::move(levels))
    {}

    //! Access a level in the pyramid.
    //! Each level contains the Transform to map a point from the original image to
    //! the level image and the image at that level.
    //! @param index The index of the level to access.
    //! @return The level at the given index.
    [[nodiscard]] constexpr const PyramidLevel<ImageT, TransformT> &level(size_t index) const
    {
      assert(index < mLevels.size());
      return mLevels[index];
    }

    //! Access an image in the pyramid.
    //! @param index The index of the level to access.
    //! @return The image at the given index.
    [[nodiscard]] constexpr const auto &image(size_t index) const {
      assert(index < mLevels.size());
      return mLevels[index].image();
    }

    //! Access transform to a level in the pyramid.
    //! @param index The index of the level to access.
    //! @return The transform to the level at the given index.
    [[nodiscard]] constexpr const auto &transformTo(size_t index) const {
      assert(index < mLevels.size());
      return mLevels[index].transformTo();
    }

    //! Access transform from a level in the pyramid.
    //! @param index The index of the level to access.
    //! @return The transform from the level at the given index.
    [[nodiscard]] constexpr const auto &transformFrom(size_t index) const {
      assert(index < mLevels.size());
      return mLevels[index].transformFrom();
    }

    //! Find the pyramid level that best matches the scale and translation.
    //! @param target Target scale.
    //! @return The pyramid level that best matches the scale and translation.
    [[nodiscard]] const PyramidLevel<ImageT, TransformT> &findLevel(const TransformT &target) const
    {
      if(mLevels.empty()) {
        throw std::runtime_error("ImagePyramid::findLevel: No levels in the pyramid.");
      }
      // Closest scale, measured as the summed |log| of the per-axis scale ratios (so 2x too big and 2x too small
      // are equally far). (This called a nonexistent transform() and didn't compile; it also compared
      // |1 - norm(ratio)|, which is sqrt(2) - 1 for an exact 2-D match.)
      float best = std::numeric_limits<float>::max();
      const PyramidLevel<ImageT, TransformT> *bestLevel = nullptr;
      for(const auto &level : mLevels) {
        const auto levelScale = level.transformTo().scaleVector();
        const auto targetScale = target.scaleVector();
        float diff = 0;
        for(Eigen::Index i = 0; i < levelScale.size(); ++i)
          diff += std::abs(std::log(float(levelScale[i]) / float(targetScale[i])));
        if(diff < best) {
          best = diff;
          bestLevel = &level;
        }
      }
      return *bestLevel;
    }

    //! Find level at which the area is scaled by 'scale'
    [[nodiscard]]
    constexpr size_t findAreaScale(float scale) const {
      if(mLevels.empty()) {
        SPDLOG_WARN("ImagePyramid::findAreaScale is empty");
        throw std::runtime_error("ImagePyramid::findAreaScale is empty");
      }
      // This assumes the first entry is the original image.
      auto baseArea = float(mLevels[0].image().range().area());
      float bestScaleError = std::abs(1.0f - scale);
      size_t bestLevel = 0;
      for(size_t i = 1; i < mLevels.size(); ++i) {
        auto area = float(mLevels[i].image().range().area());
        auto scaleError = std::abs((area / baseArea) - scale);
        if(scaleError < bestScaleError) {
          bestScaleError = scaleError;
          bestLevel = i;
        }
      }
      return bestLevel;
    }

    //! @brief Find the pyramid level that best matches the given area scaling.
    //! This is shorthand for findLevel(findAreaScale(areaScale)).
    //! @param areaScale The target area scaling.
    //! @return The pyramid level that best matches the area scaling.
    [[nodiscard]]
    constexpr const PyramidLevel<ImageT, TransformT> &levelFromAreaScale(float areaScale)
    { return level(findAreaScale(areaScale)); }

    //! Add a level to the pyramid.
    //! @param level The level to add.
    constexpr void addLevel(const PyramidLevel<ImageT, TransformT> &level)
    {
      mLevels.push_back(level);
    }

    //! Access the number of levels in the pyramid.
    //! @return The number of levels in the pyramid.
    [[nodiscard]] constexpr size_t numLevels() const
    {
      return mLevels.size();
    }

  private:
    std::vector<PyramidLevel<ImageT, TransformT>> mLevels;
  };


  //! @brief The pixels of a pyramid level, before padding, as buildImagePyramid() makes them.
  //! Level pixel i is the mean of image cells [i s, (i + 1) s), for s image pixels per level pixel; these are the
  //! pixels whose cells are all in the image.
  //! @param imageRange The range of the full image.
  //! @param levelScale The level's scale alone (1 / s, no translation). Not the level's transform, which also has a
  //!  half pixel term.
  template <typename TransformT = ScaleTranslate<float, 2>>
  [[nodiscard]] IndexRange<2> pyramidLevelRange(const IndexRange<2> &imageRange, const TransformT &levelScale)
  {
    const Range<float, 2> cells(toPoint<float>(imageRange.min()), toPoint<float>(imageRange.max() + toIndex(1, 1)));
    return toInnerIndexRange(levelScale(cells)).shrinkMax(1);
  }

  //! Create an image pyramid from an image.
  //! @param fullImg The image to create the pyramid from.
  //! @param subImg The summed area table of the image.
  //! @param numLevels Maximum number of levels in the pyramid.
  //! @param scale The scale factor between levels.
  //! @param pad The amount of padding to add to the image.
  //! @param minArea The minimum area of a level, if the area is less than this the pyramid is truncated.
  //! @return The image pyramid.
  template <typename PixelT, typename DataT,typename TransformT = ScaleTranslate<float, 2>>
  ImagePyramid<Array<PixelT,2>, TransformT> buildImagePyramid(
    const Array<PixelT,2> &fullImg,
    const SummedAreaTable<DataT> &subImg,
    size_t numLevels,
    Vector<float, 2> scale,
    unsigned pad = 0,
    int minArea = 255
    )
  {
    ImagePyramid<Array<PixelT,2>, TransformT> pyramid;
    TransformT levelScale;
    // Put in the first level.
    pyramid.addLevel(PyramidLevel(fullImg, levelScale));
    for(size_t i = 1; i < numLevels; ++i) {
      levelScale.scale(scale.cwiseInverse());
      const IndexRange<2> sampleRange = pyramidLevelRange(fullImg.range(), levelScale);
      //SPDLOG_INFO("Level {} Scale:{} levelScale:{} sampleRange:{} Area:{} ",i, scale, levelScale,sampleRange,sampleRange.area());
      if(sampleRange.area() < minArea) {
        break;
      }
      const IndexRange<2> fullRange = sampleRange.expand(int(pad));
      Array<PixelT, 2> newImage(fullRange, uninitialised);
      const Vector<float,2> invScale = levelScale.scaleVector().cwiseInverse();
      auto sampleImg = clipUnsafe(newImage,sampleRange);
      assert(sampleImg.range().area() > 0);
      //SPDLOG_INFO("SampleImg:{} ", sampleImg.range());
      subImg.sampleGrid(sampleImg, invScale, toVector<float>(0,0));
      if(pad > 0) {
        // If we've padded the image then we need to set the padding to zero.
        mirrorEdges(newImage, pad);
      }
      // Level pixel i is the mean of image cells [i s, (i+1) s), centred at image (i + 0.5) s - 0.5, so the
      // level transform is image -> level: x / s + 0.5 (1/s - 1), not a pure scale.
      TransformT org2level;
      org2level.scale(levelScale.scaleVector());
      org2level.translate(0.5f * (levelScale.scaleVector() - Vector<float, 2>::Ones()));
      pyramid.addLevel(PyramidLevel(newImage, org2level));
    }
    return pyramid;
  }

  //! Create an image pyramid from an image.
  //! @param fullImg The image to create the pyramid from.
  //! @param numLevels Maximum number of levels in the pyramid.
  //! @param scale The scale factor between levels.
  //! @param pad The amount of padding to add to the image.
  //! @param minArea The minimum area of a level, if the area is less than this the pyramid is truncated.
  //! @return The image pyramid.
  template <typename ImageT, typename DataT = typename ImageT::value_type,  typename TransformT = ScaleTranslate<float, 2>>
    requires WindowedArray<ImageT, DataT, 2>
  ImagePyramid<ImageT, TransformT> buildImagePyramid(
    const ImageT &img,
    size_t numLevels,
    Vector<float, 2> scale,
    unsigned pad = 0,
    int minArea = 16)
  {
    if constexpr(std::is_floating_point_v<DataT>) {
      auto sumImg = SummedAreaTable<double>::buildTable(img);
      return buildImagePyramid(img, sumImg, numLevels, scale, pad, minArea);
    } else {
      auto sumImg = SummedAreaTable<int64_t>::buildTable(img);
      return buildImagePyramid(img, sumImg, numLevels, scale, pad, minArea);
    }
  }

}// namespace Ravl2
