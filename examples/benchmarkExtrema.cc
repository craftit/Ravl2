#include <chrono>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <CLI/CLI.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Resource.hh"
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaER.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaLinear.hh"
#include "Ravl2/Video/VideoIO.hh"

namespace
{
  using Clock = std::chrono::steady_clock;
  using Duration = Clock::duration;
  using ImageT = Ravl2::Array<uint8_t, 2>;

  enum class Mode
  {
    Boundary,
    Mask,
    Callback
  };

  struct PhaseTimes
  {
    Duration sorting {};
    Duration regions {};
    Duration thresholds {};
    Duration growing {};

    PhaseTimes &operator+=(const PhaseTimes &other)
    {
      sorting += other.sorting;
      regions += other.regions;
      thresholds += other.thresholds;
      growing += other.growing;
      return *this;
    }
  };

  struct FrameResult
  {
    PhaseTimes times;
    uint64_t regionCount = 0;
    uint64_t thresholdCount = 0;
    uint64_t candidateArea = 0;
    uint64_t outputCount = 0;
    uint64_t outputArea = 0;
    uint64_t outputWithHoles = 0;
    std::array<std::array<uint64_t, 3>, 4> sizeHoleHistogram {};
    uint64_t checksum = 14695981039346656037ULL;
  };

  void updateChecksum(uint64_t &checksum, uint64_t value)
  {
    for(unsigned i = 0; i < sizeof(value); ++i) {
      checksum ^= (value >> (i * 8)) & 0xffU;
      checksum *= 1099511628211ULL;
    }
  }

  class TimedSegmentExtrema : public Ravl2::SegmentExtrema<uint8_t>
  {
  public:
    using SegmentExtrema::SegmentExtrema;

    FrameResult process(const ImageT &image, Mode mode)
    {
      FrameResult result;
      const auto callback = [](const Ravl2::Index<2> &, int, uint32_t) {};

      auto start = Clock::now();
      if(!sortPixels(image))
        throw std::runtime_error("Failed to sort image pixels");
      result.times.sorting = Clock::now() - start;

      start = Clock::now();
      GenerateRegions();
      result.times.regions = Clock::now() - start;

      start = Clock::now();
      thresholds();
      result.times.thresholds = Clock::now() - start;

      auto end = mRegionMap.begin() + mLabelAlloc;
      for(auto region = mRegionMap.begin(); region != end; ++region) {
        if(region->mThresh.empty())
          continue;
        ++result.regionCount;
        for(const auto &threshold : region->mThresh) {
          ++result.thresholdCount;
          result.candidateArea += threshold.mArea;
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[0]));
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[1]));
          updateChecksum(result.checksum, static_cast<uint32_t>(threshold.mThresh));
          updateChecksum(result.checksum, threshold.mArea);
          if(mode == Mode::Callback)
            callback(region->mMinat, threshold.mThresh, threshold.mArea);
        }
      }

      if(mode == Mode::Boundary) {
        start = Clock::now();
        auto boundaries = growRegionBoundary(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = boundaries.size();
        for(const auto &boundary : boundaries) {
          const uint64_t area = static_cast<uint64_t>(boundary.area());
          result.outputArea += area;
          updateChecksum(result.checksum, area);
          updateChecksum(result.checksum, boundary.size());
        }
      } else if(mode == Mode::Mask) {
        start = Clock::now();
        auto masks = growRegionMask(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = masks.size();
        for(const auto &mask : masks) {
          uint64_t area = 0;
          for(auto pixel = mask.begin(); pixel.valid(); ++pixel) {
            if(*pixel == 1)
              ++area;
          }
          result.outputArea += area;
          updateChecksum(result.checksum, area);
        }
      } else {
        result.outputCount = result.thresholdCount;
        result.outputArea = result.candidateArea;
        for(auto region = mRegionMap.begin(); region != end; ++region)
          region->mThresh.clear();
      }
      return result;
    }
  };

  class TimedSegmentExtremaLinear : public Ravl2::SegmentExtremaLinear<uint8_t>
  {
  public:
    using SegmentExtremaLinear::SegmentExtremaLinear;

    FrameResult process(const ImageT &image, Mode mode)
    {
      FrameResult result;
      const auto callback = [](const Ravl2::Index<2> &, int, uint32_t) {};

      auto start = Clock::now();
      generateRegions(image);
      result.times.regions = Clock::now() - start;

      start = Clock::now();
      thresholds();
      result.times.thresholds = Clock::now() - start;

      auto end = mRegionMap.begin() + mLabelAlloc;
      for(auto region = mRegionMap.begin(); region != end; ++region) {
        if(region->mThresh.empty())
          continue;
        ++result.regionCount;
        for(const auto &threshold : region->mThresh) {
          ++result.thresholdCount;
          result.candidateArea += threshold.mArea;
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[0]));
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[1]));
          updateChecksum(result.checksum, static_cast<uint32_t>(threshold.mThresh));
          updateChecksum(result.checksum, threshold.mArea);
          if(mode == Mode::Callback)
            callback(region->mMinat, threshold.mThresh, threshold.mArea);
        }
      }

      if(mode == Mode::Boundary) {
        start = Clock::now();
        auto boundaries = growRegionBoundary(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = boundaries.size();
        for(const auto &boundary : boundaries) {
          const uint64_t area = static_cast<uint64_t>(boundary.area());
          result.outputArea += area;
          updateChecksum(result.checksum, area);
          updateChecksum(result.checksum, boundary.size());
        }
      } else if(mode == Mode::Mask) {
        start = Clock::now();
        auto masks = growRegionMask(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = masks.size();
        for(const auto &mask : masks) {
          uint64_t area = 0;
          for(auto pixel = mask.begin(); pixel.valid(); ++pixel) {
            if(*pixel == 1)
              ++area;
          }
          result.outputArea += area;
          updateChecksum(result.checksum, area);
        }
      } else {
        result.outputCount = result.thresholdCount;
        result.outputArea = result.candidateArea;
        for(auto region = mRegionMap.begin(); region != end; ++region)
          region->mThresh.clear();
      }
      return result;
    }
  };

  class TimedSegmentExtremaER : public Ravl2::SegmentExtremaER<uint8_t>
  {
  public:
    using SegmentExtremaER::SegmentExtremaER;

    FrameResult process(const ImageT &image, Mode mode)
    {
      FrameResult result;
      const auto callback = [](const Ravl2::Index<2> &, int, uint32_t) {};

      auto start = Clock::now();
      if(!sortPixels(image))
        throw std::runtime_error("Failed to sort image pixels");
      result.times.sorting = Clock::now() - start;

      start = Clock::now();
      generateRegions(mEulerStats);
      result.times.regions = Clock::now() - start;

      start = Clock::now();
      selectRegions();
      result.times.thresholds = Clock::now() - start;

      auto end = mRegionMap.begin() + mLabelAlloc;
      for(auto region = mRegionMap.begin(); region != end; ++region) {
        if(region->mThresh.empty())
          continue;
        ++result.regionCount;
        for(const auto &threshold : region->mThresh) {
          ++result.thresholdCount;
          result.candidateArea += threshold.mArea;
          const uint32_t holes = static_cast<uint32_t>(std::max(0, 1 - threshold.mEuler));
          result.outputWithHoles += holes > 0;
          const size_t sizeBin = threshold.mArea <= 64 ? 0 : threshold.mArea <= 256 ? 1
            : threshold.mArea <= 1024                                               ? 2
                                                                                    : 3;
          const size_t holeBin = holes == 0 ? 0 : holes == 1 ? 1
                                                             : 2;
          ++result.sizeHoleHistogram[sizeBin][holeBin];
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[0]));
          updateChecksum(result.checksum, static_cast<uint32_t>(region->mMinat[1]));
          updateChecksum(result.checksum, static_cast<uint32_t>(threshold.mThresh));
          updateChecksum(result.checksum, threshold.mArea);
          if(mode == Mode::Callback)
            callback(region->mMinat, threshold.mThresh, threshold.mArea);
        }
      }

      if(mode == Mode::Boundary) {
        start = Clock::now();
        auto boundaries = growRegionBoundary(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = boundaries.size();
        for(const auto &boundary : boundaries) {
          const uint64_t area = static_cast<uint64_t>(boundary.area());
          result.outputArea += area;
          updateChecksum(result.checksum, area);
          updateChecksum(result.checksum, boundary.size());
        }
      } else if(mode == Mode::Mask) {
        start = Clock::now();
        auto masks = growRegionMask(image);
        result.times.growing = Clock::now() - start;
        result.outputCount = masks.size();
        for(const auto &mask : masks) {
          uint64_t area = 0;
          for(auto pixel = mask.begin(); pixel.valid(); ++pixel) {
            if(*pixel == 1)
              ++area;
          }
          result.outputArea += area;
          updateChecksum(result.checksum, area);
        }
      } else {
        result.outputCount = result.thresholdCount;
        result.outputArea = result.candidateArea;
        for(auto region = mRegionMap.begin(); region != end; ++region)
          region->mThresh.clear();
      }
      return result;
    }
  };

  double milliseconds(Duration duration)
  {
    return std::chrono::duration<double, std::milli>(duration).count();
  }
}

int main(int argc, char **argv)
{
  CLI::App app{"SegmentExtrema video benchmark (decode is excluded from segmentation timings)"};
  std::string filePath = "sample-5s.mp4";
  std::string algorithmName = "matas";
  std::string erSelect = "mser";
  std::string modeName = "boundary";
  int minSize = 12;
  int minMargin = 10;
  int limit = 255;
  size_t frameLimit = 0;
  size_t repeat = 1;
  bool invert = false;
  bool rejectBorder = false;
  int maxHoles = -1;
  int stableDelta = 5;
  double maxVariation = 0.25;
  double minAreaRatio = 1.15;
  bool stableOnly = false;

  app.add_option("-i,--input", filePath, "Input video file");
  app.add_option("--algorithm", algorithmName, "Extractor: matas, linear, or er");
  app.add_option("--er-select", erSelect, "ER selection: mser or stable");
  app.add_option("--max-holes", maxHoles, "ER filter maximum holes (-1 disables the filter)");
  app.add_option("--stable-delta", stableDelta, "ER stable-level radius in intensity levels");
  app.add_option("--max-variation", maxVariation, "ER stable-level maximum area variation");
  app.add_option("--ms", minSize, "Minimum region size");
  app.add_option("--mm", minMargin, "Minimum stability margin");
  app.add_option("-l,--limit", limit, "Maximum pixel value considered");
  app.add_option("--frames", frameLimit, "Maximum frames to preload (0 means all frames)");
  app.add_option("--repeat", repeat, "Number of benchmark passes over the preloaded frames");
  app.add_option("--mode", modeName, "Output mode: boundary, mask, or callback");
  app.add_flag("--inv", invert, "Invert luma before segmentation");
  app.add_flag("--reject-border", rejectBorder, "Reject regions that touch the image boundary");
  app.add_option("--min-area-ratio", minAreaRatio, "Minimum area ratio between a region's thresholds");
  app.add_flag("--stable-only", stableOnly, "Report only levels where the margin is a local maximum");
  CLI11_PARSE(app, argc, argv);

  if(minSize <= 0 || minMargin < 0 || limit < 0 || repeat == 0) {
    std::cerr << "--ms and --repeat must be positive; --mm and --limit must be non-negative\n";
    return EXIT_FAILURE;
  }

  if(algorithmName != "matas" && algorithmName != "linear" && algorithmName != "er") {
    std::cerr << "Invalid --algorithm: expected matas, linear, or er\n";
    return EXIT_FAILURE;
  }
  if(erSelect != "mser" && erSelect != "stable") {
    std::cerr << "Invalid --er-select: expected mser or stable\n";
    return EXIT_FAILURE;
  }
  if(maxHoles < -1 || stableDelta <= 0 || !std::isfinite(maxVariation) || maxVariation < 0.0) {
    std::cerr << "Invalid ER selector or hole-filter parameter\n";
    return EXIT_FAILURE;
  }

  Mode mode;
  if(modeName == "boundary")
    mode = Mode::Boundary;
  else if(modeName == "mask")
    mode = Mode::Mask;
  else if(modeName == "callback")
    mode = Mode::Callback;
  else {
    std::cerr << "Invalid --mode: expected boundary, mask, or callback\n";
    return EXIT_FAILURE;
  }

  try {
    Ravl2::Video::initIO();
    Ravl2::addResourcePath("data", RAVL_SOURCE_DIR "/data");
    if(!std::filesystem::exists(filePath)) {
      std::string resourcePath = Ravl2::findFileResource("data", filePath);
      if(resourcePath.empty()) {
        std::cerr << "Input video not found: " << filePath << '\n';
        return EXIT_FAILURE;
      }
      filePath = std::move(resourcePath);
    }

    using VideoFrameT = Ravl2::YCbCr420Image<uint8_t, Ravl2::YCbCrFamily::BT709Limited>;
    const auto decodeStart = Clock::now();
    auto inputStream = Ravl2::openInputStream<VideoFrameT>(filePath, Ravl2::defaultLoadFormatHint(false));
    if(!inputStream.valid()) {
      std::cerr << "Failed to open input video: " << filePath << '\n';
      return EXIT_FAILURE;
    }

    std::vector<ImageT> frames;
    for(const auto &decodedFrame : inputStream) {
      ImageT luma = Ravl2::clone(decodedFrame.plane<0>().data());
      if(invert) {
        for(auto pixel = luma.begin(); pixel.valid(); ++pixel)
          *pixel = uint8_t(255 - *pixel);
      }
      frames.push_back(std::move(luma));
      if(frameLimit > 0 && frames.size() >= frameLimit)
        break;
    }
    const Duration decodeTime = Clock::now() - decodeStart;
    if(frames.empty()) {
      std::cerr << "No frames decoded from: " << filePath << '\n';
      return EXIT_FAILURE;
    }

    PhaseTimes totalTimes;
    uint64_t totalRegionCount = 0;
    uint64_t totalThresholdCount = 0;
    uint64_t totalCandidateArea = 0;
    uint64_t totalOutputCount = 0;
    uint64_t totalOutputArea = 0;
    uint64_t totalOutputWithHoles = 0;
    std::array<std::array<uint64_t, 3>, 4> sizeHoleHistogram {};
    uint64_t checksum = 14695981039346656037ULL;
    const size_t frameCount = frames.size() * repeat;
    uint64_t pixelCount = 0;

    const auto benchmarkStart = Clock::now();
    const auto run = [&](auto &segment) {
      segment.setRejectBorderRegions(rejectBorder);
      segment.setMinAreaRatio(minAreaRatio);
      segment.setStableLevelsOnly(stableOnly);
      for(size_t pass = 0; pass < repeat; ++pass) {
        for(const auto &frame : frames) {
          FrameResult result = segment.process(frame, mode);
          totalTimes += result.times;
          totalRegionCount += result.regionCount;
          totalThresholdCount += result.thresholdCount;
          totalCandidateArea += result.candidateArea;
          totalOutputCount += result.outputCount;
          totalOutputArea += result.outputArea;
          totalOutputWithHoles += result.outputWithHoles;
          for(size_t sizeBin = 0; sizeBin < sizeHoleHistogram.size(); ++sizeBin) {
            for(size_t holeBin = 0; holeBin < sizeHoleHistogram[sizeBin].size(); ++holeBin)
              sizeHoleHistogram[sizeBin][holeBin] += result.sizeHoleHistogram[sizeBin][holeBin];
          }
          pixelCount += static_cast<uint64_t>(frame.range().area());
          updateChecksum(checksum, result.checksum);
        }
      }
    };
    if(algorithmName == "linear") {
      TimedSegmentExtremaLinear segment(minSize, minMargin, limit);
      run(segment);
    } else if(algorithmName == "er") {
      TimedSegmentExtremaER segment(minSize, minMargin, limit);
      if(erSelect == "stable")
        segment.selectStableLevels(stableDelta, maxVariation);
      if(maxHoles >= 0) {
        segment.setLevelFilter([maxHoles](const Ravl2::ExtremaLevelInfo &info) {
          return info.holes() <= maxHoles;
        });
      }
      run(segment);
    } else {
      TimedSegmentExtrema segment(minSize, minMargin, limit);
      run(segment);
    }
    const Duration wallTime = Clock::now() - benchmarkStart;
    const Duration phaseTime = totalTimes.sorting + totalTimes.regions + totalTimes.thresholds + totalTimes.growing;
    const double seconds = std::chrono::duration<double>(phaseTime).count();

    std::cout << "Input: " << filePath << "\n"
              << "Mode: " << modeName << (invert ? " (inverted)" : "") << "\n"
              << "Algorithm: " << algorithmName << "\n"
              << "Frames: " << frames.size() << " x " << repeat << " = " << frameCount << "\n"
              << "Decode + preload (excluded): " << std::fixed << std::setprecision(2) << milliseconds(decodeTime) << " ms\n"
              << "\nPhase timings (decode excluded)\n"
              << std::left << std::setw(16) << "Phase" << std::right << std::setw(14) << "Total ms" << std::setw(14) << "ms/frame" << '\n';

    const auto printPhase = [frameCount](const char *name, Duration duration) {
      std::cout << std::left << std::setw(16) << name << std::right << std::setw(14) << std::fixed << std::setprecision(3)
                << milliseconds(duration) << std::setw(14) << milliseconds(duration) / static_cast<double>(frameCount) << '\n';
    };
    printPhase("Sort", totalTimes.sorting);
    printPhase("Regions", totalTimes.regions);
    printPhase("Thresholds", totalTimes.thresholds);
    printPhase("Grow", totalTimes.growing);
    std::cout << "Wall time: " << milliseconds(wallTime) << " ms\n"
              << "Timed throughput: " << std::setprecision(2) << (seconds > 0 ? static_cast<double>(frameCount) / seconds : 0.0) << " frames/s, "
              << (seconds > 0 ? static_cast<double>(pixelCount) / seconds / 1'000'000.0 : 0.0) << " Mpixel/s\n"
              << "Detected regions: " << totalRegionCount << ", thresholds: " << totalThresholdCount << '\n'
              << "Output regions: " << totalOutputCount << ", output area: " << totalOutputArea
              << ", candidate area: " << totalCandidateArea << '\n'
              << "Checksum: " << checksum << '\n';
    if(algorithmName == "er") {
      std::cout << "Regions with holes: " << totalOutputWithHoles << "\n"
                << "Size-vs-holes histogram (area bins <=64, <=256, <=1024, >1024; hole bins 0, 1, 2+):\n";
      for(size_t sizeBin = 0; sizeBin < sizeHoleHistogram.size(); ++sizeBin) {
        for(size_t holeBin = 0; holeBin < sizeHoleHistogram[sizeBin].size(); ++holeBin) {
          if(holeBin != 0)
            std::cout << ' ';
          std::cout << sizeHoleHistogram[sizeBin][holeBin];
        }
        std::cout << '\n';
      }
    }
  } catch(const std::exception &error) {
    std::cerr << "Benchmark failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}