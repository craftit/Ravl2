//
// Created by charles galambos on 25/08/2024.
//

#include <opencv2/opencv.hpp>
#include <opencv2/videoio.hpp>

#include "Ravl2/OpenCV/Image.hh"
#include "Ravl2/OpenCV/ImageIO.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/IO/InputFormat.hh"
#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/InputStreamContainer.hh"
#include "Ravl2/IO/Save.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Pixel/Colour.hh"
#include "Ravl2/OpenCV/Display.hh"

#include <algorithm>
#include <cctype>

namespace Ravl2
{
  void initOpenCVImageIO()
  {
    initOpenCVDisplay();
    initColourConversion();
  }
  namespace
  {
    std::string cvMatType2str(int type) {
      std::string r;

      uchar depth = uchar(type & CV_MAT_DEPTH_MASK);
      uchar chans = uchar(1 + (type >> CV_CN_SHIFT));

      switch ( depth ) {
        case CV_8U:  r = "8U"; break;
        case CV_8S:  r = "8S"; break;
        case CV_16U: r = "16U"; break;
        case CV_16S: r = "16S"; break;
        case CV_32S: r = "32S"; break;
        case CV_32F: r = "32F"; break;
        case CV_64F: r = "64F"; break;
        default:     r = "User"; break;
      }

      r += "C";
      r += char(chans+'0');

      return r;
    }

    //! Loading images.
    //! Given a probe 'ctx' load the image in the format with the lowest conversion loss.

    template <typename ViaPixelT, unsigned N = 2>
    std::optional<ConversionChain> conversionPlan(const ProbeInputContext &ctx)
    {
      using ViaT = Ravl2::Array<ViaPixelT, N>;
      std::optional<ConversionChain> convChain = typeConverterMap().find(ctx.mTargetType, typeid(ViaT));
      if(!convChain.has_value()) {
        SPDLOG_WARN("No conversion chain found for {} <- {}", typeName(ctx.mTargetType), typeName(typeid(ViaT)));
        return std::nullopt;
      }
      static auto convType = makeTypeConversion<ViaT, cv::Mat>([](cv::Mat img) -> ViaT { return toArray<ViaPixelT, 2>(img); }, 1.0f);
      return convChain.value().prepend(convType);
    }

    //! Loading images.

    template <typename ViaPixelT, unsigned N = 2>
    std::optional<StreamInputPlan> makePlan(cv::Mat img, const ProbeInputContext &ctx)
    {
      using ViaT = Ravl2::Array<ViaPixelT, N>;
      std::optional<ConversionChain> convChain = typeConverterMap().find(ctx.mTargetType, typeid(ViaT));
      if(!convChain.has_value())
        return std::nullopt;
      return StreamInputPlan {std::make_shared<InputStreamContainer<ViaT>>(toArray<ViaPixelT, N>(img)), convChain.value(), convChain.value().conversionLoss()};
    }

    //! 16-bit colour from OpenCV's BGR(A) order. (OpenCV images held 16-bit colour that RAVL2 couldn't load.)
    template <typename PixelT>
    Array<PixelT, 2> fromCv16Colour(const cv::Mat &img)
    {
      constexpr int channels = int(PixelT::channel_count);
      assert(img.depth() == CV_16U && img.channels() == channels);
      Array<PixelT, 2> out({img.rows, img.cols});
      for(int r = 0; r < img.rows; ++r) {
        const auto *row = img.ptr<uint16_t>(r);
        for(int c = 0; c < img.cols; ++c) {
          const uint16_t *p = row + c * channels;
          auto &o = out(r, c);
          o[0] = p[2];// R
          o[1] = p[1];// G
          o[2] = p[0];// B
          if constexpr(channels == 4)
            o[3] = p[3];
        }
      }
      return out;
    }

    //! 16-bit colour to OpenCV's BGR(A) order.
    template <typename PixelT>
    cv::Mat toCv16Colour(const Array<PixelT, 2> &img)
    {
      constexpr int channels = int(PixelT::channel_count);
      const auto range = img.range();
      cv::Mat out(range.size(0), range.size(1), CV_MAKETYPE(CV_16U, channels));
      for(int r = 0; r < out.rows; ++r) {
        auto *row = out.ptr<uint16_t>(r);
        for(int c = 0; c < out.cols; ++c) {
          const PixelT p = img(range.min(0) + r, range.min(1) + c);
          uint16_t *o = row + c * channels;
          o[0] = p[2];
          o[1] = p[1];
          o[2] = p[0];
          if constexpr(channels == 4)
            o[3] = p[3];
        }
      }
      return out;
    }

    //! A plan from an image already converted to a RAVL2 type.
    template <typename ViaT>
    std::optional<StreamInputPlan> makePlanFrom(ViaT image, const ProbeInputContext &ctx)
    {
      std::optional<ConversionChain> convChain = typeConverterMap().find(ctx.mTargetType, typeid(ViaT));
      if(!convChain.has_value())
        return std::nullopt;
      return StreamInputPlan {std::make_shared<InputStreamContainer<ViaT>>(std::move(image)), convChain.value(), convChain.value().conversionLoss()};
    }

    //! Loading images.

    [[maybe_unused]] bool g_regFmt = inputFormatMap().add(std::make_shared<InputFormatCall>("OpenCV", "png,jpg,jpeg,bmp,tiff", "file", -1, [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan> {
      //! If we are looking for a cv::Mat, we can just read the file directly.
      if(ctx.mTargetType == typeid(cv::Mat)) {
        auto strm = std::make_shared<StreamInputCall<cv::Mat>>([filename = ctx.mFilename](std::streampos &pos) -> std::optional<cv::Mat> {
          if(pos != 0)
            return std::nullopt;
          return cv::imread(filename, cv::IMREAD_UNCHANGED);
        });
        if(ctx.mVerbose) {
          SPDLOG_INFO("Plan made for opened OpenCV image file: {}", ctx.mFilename);
        }
        return StreamInputPlan {strm, {}, 1.0f};
      }
      // Apply some heuristics to determine the type of the image we want to load.
      // Ideally this would be delt with in the type converter, but opencv gives
      // us no information about the colour space of the image.
      int readMode = cv::IMREAD_UNCHANGED;
      if(ctx.mTargetType == typeid(Array<uint8_t, 2>) || ctx.mTargetType == typeid(Array<PixelY8, 2>)) {
        readMode = cv::IMREAD_GRAYSCALE;
      } else if(ctx.mTargetType == typeid(Array<uint16_t, 2>)
        || ctx.mTargetType == typeid(Array<int16_t, 2>)
        || ctx.mTargetType == typeid(Array<PixelZ16, 2>)
        || ctx.mTargetType == typeid(Array<PixelY16, 2>)
         || ctx.mTargetType == typeid(Array<int8_t, 2>)
         || ctx.mTargetType == typeid(Array<int32_t, 2>)
         || ctx.mTargetType == typeid(Array<float, 2>) || ctx.mTargetType == typeid(Array<double, 2>)) {
        readMode = cv::IMREAD_GRAYSCALE + cv::IMREAD_ANYDEPTH;
      } else if(ctx.mTargetType == typeid(Array<PixelBGR8, 2>) || ctx.mTargetType == typeid(Array<PixelRGB8, 2>)
                || ctx.mTargetType == typeid(RGBPlanarImage<float>) || ctx.mTargetType == typeid(RGBPlanarImage<uint8_t>)) {
        readMode = cv::IMREAD_COLOR;
      } else if(ctx.mTargetType == typeid(Array<PixelRGB16, 2>) || ctx.mTargetType == typeid(RGBPlanarImage<uint16_t>)) {
        readMode = cv::IMREAD_COLOR | cv::IMREAD_ANYDEPTH;
      }
      // Targets with alpha (RGBA8/16, BGRA8, RGBAPlanarImage) read the file unchanged: IMREAD_COLOR drops alpha.

      // The best we can do is loaded it directly and look for a conversion.
      cv::Mat img = cv::imread(ctx.mFilename, readMode);
      if(img.empty()) {
        if(ctx.mVerbose) {
          SPDLOG_INFO("Failed to load image: {}", ctx.mFilename);
        }
        return std::nullopt;
      }
      int depth = CV_MAT_DEPTH(img.type());
      int channels = CV_MAT_CN(img.type());
      int baseType = CV_MAT_TYPE(img.type());


      if(ctx.mVerbose) {
        SPDLOG_INFO("Got opencv image type: {} for {} ", cvMatType2str(img.type()), ctx.mFilename);
      }

      switch(img.type()) {
        case CV_8UC1: {
          return makePlan<uint8_t>(img, ctx);
        }
        case CV_8SC1: {
          return makePlan<int8_t>(img, ctx);
        }
        case CV_16UC1: {
          return makePlan<uint16_t>(img, ctx);
        }
        case CV_16SC1: {
          return makePlan<int16_t>(img, ctx);
        }
        case CV_32SC1: {
          return makePlan<int32_t>(img, ctx);
        }
        case CV_32FC1: {
          return makePlan<float>(img, ctx);
        }
        case CV_64FC1: {
          return makePlan<double>(img, ctx);
        }
        case CV_8UC3: {
          return makePlan<PixelBGR8>(img, ctx);
        }
        case CV_8UC4: {
          return makePlan<PixelBGRA8>(img, ctx);
        }
        case CV_16UC3: {
          return makePlanFrom(fromCv16Colour<PixelRGB16>(img), ctx);
        }
        case CV_16UC4: {
          return makePlanFrom(fromCv16Colour<PixelRGBA16>(img), ctx);
        }
        default: break;
      }

      SPDLOG_WARN("Don't know how to convert OpenCV image type: {}.  Depth:{} Channels:{} baseType:{}", img.type(), depth, channels, baseType);
      return std::nullopt;
    }));

    //! Saving images.

    [[maybe_unused]] bool g_regFmt1 = outputFormatMap().add(std::make_shared<OutputFormatCall>("OpenCV", "png,jpg,jpeg,bmp,tiff", "file", -1, [](const ProbeOutputContext &ctx) -> std::optional<StreamOutputPlan> {
      //! If we are looking for a cv::Mat, we can just write the file directly.
      if(ctx.mSourceType == typeid(cv::Mat)) {
        auto strm = std::make_unique<StreamOutputCall<cv::Mat>>([filename = ctx.mFilename](const cv::Mat &img, std::streampos pos) -> std::streampos {
          if(pos != 0) {
            throw std::runtime_error("OpenCV output format does not support seeking.");
          }
          cv::imwrite(filename, img);
          return 0;
        });
        return StreamOutputPlan {std::move(strm), {}, 1.0f};
      }
      std::optional<ConversionChain> convChain = typeConverterMap().find(typeid(cv::Mat), ctx.mSourceType);
      if(convChain.has_value()) {
        auto strm = std::make_unique<StreamOutputCall<cv::Mat>>([filename = ctx.mFilename](const cv::Mat &img, std::streampos pos) -> std::streampos {
          if(pos != 0) {
            throw std::runtime_error("OpenCV output format does not support seeking.");
          }
          cv::imwrite(filename, img);
          return 0;
        });
        return StreamOutputPlan {std::move(strm), convChain.value(), convChain.value().conversionLoss()};
      } else {
        SPDLOG_TRACE("No conversion chain found for {} <- {}", typeName(typeid(cv::Mat)), typeName(ctx.mSourceType));
      }

      return std::nullopt;
    }));

    std::optional<StreamInputPlan> makeVideoCapturePlan(cv::VideoCapture &videoCapture, const ProbeInputContext &ctx)
    {
      // We need to read a frame to get the type of the video.
      cv::Mat firstFrame;
      videoCapture >> firstFrame;

      std::optional<ConversionChain> thePlan;
      switch(firstFrame.type()) {
        case CV_8UC1: {
          thePlan = conversionPlan<uint8_t>(ctx);
        } break;
        case CV_8SC1: {
          thePlan = conversionPlan<int8_t>(ctx);
        } break;
        case CV_16UC1: {
          thePlan = conversionPlan<uint16_t>(ctx);
        } break;
        case CV_16SC1: {
          thePlan = conversionPlan<int16_t>(ctx);
        } break;
        case CV_32SC1: {
          thePlan = conversionPlan<int32_t>(ctx);
        } break;
        case CV_32FC1: {
          thePlan = conversionPlan<float>(ctx);
        } break;
        case CV_64FC1: {
          thePlan = conversionPlan<double>(ctx);
        } break;
        // Colour capture (OpenCV delivers BGR); these weren't handled, so colour cameras couldn't be read.
        case CV_8UC3: {
          thePlan = conversionPlan<PixelBGR8>(ctx);
        } break;
        case CV_8UC4: {
          thePlan = conversionPlan<PixelBGRA8>(ctx);
        } break;
        default: break;
      }

      if(!thePlan.has_value()) {
        int depth = CV_MAT_DEPTH(firstFrame.type());
        int channels = CV_MAT_CN(firstFrame.type());
        int baseType = CV_MAT_TYPE(firstFrame.type());

        SPDLOG_WARN("Don't know how to convert OpenCV image type: {}.  Depth:{} Channels:{} baseType:{} ({})", firstFrame.type(), depth, channels, baseType, CV_8UC3);
        return std::nullopt;
      }

      auto strm = std::make_shared<StreamInputCall<cv::Mat>>([videoCapture, firstFrame, isFirst = true](std::streampos &pos) mutable -> std::optional<cv::Mat> {
        (void)pos;// Just ignore the position,  we can't seek in a video stream.
        if(isFirst) {
          isFirst = false;
          return firstFrame;
        }
        // A new Mat each time: reading into the one already returned overwrote images the caller still held.
        cv::Mat frame;
        videoCapture >> frame;
        if(frame.empty()) {
          SPDLOG_TRACE("Failed to read frame from video stream.");
          return std::nullopt;
        }
        return frame;
      });
      return StreamInputPlan {strm, thePlan.value(), thePlan.value().conversionLoss()};
    }

    //! Load a video file
    [[maybe_unused]] bool g_regFmt2 = inputFormatMap().add(std::make_shared<InputFormatCall>("OpenCV", "avi,mp4,mov", "file", -1, [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan> {
      cv::VideoCapture videoCapture;
      if(!videoCapture.open(ctx.mFilename)) {
        if(ctx.mVerbose) {
          SPDLOG_INFO("Failed to open video stream '{}'", ctx.mFilename);
        }
        return std::nullopt;
      }
      return makeVideoCapturePlan(videoCapture, ctx);
    }));

    //! Open a webcam
    //! Only a bare index ("camera://1"): device paths and URL options belong to the FFmpeg capture handler
    //! (priority 0, tried first); this is the fallback when FFmpeg can't open the device. (stoi used to accept
    //! "8?size=1280x720" as 8 and drop the options.)
    [[maybe_unused]] bool g_regFmt3 = inputFormatMap().add(std::make_shared<InputFormatCall>("OpenCV", "", "camera", -1, [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan> {
      cv::VideoCapture videoCapture;
      if(ctx.mFilename.empty() || !std::all_of(ctx.mFilename.begin(), ctx.mFilename.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
        return std::nullopt;
      try {
        int cameraId = std::stoi(ctx.mFilename);
        if(!videoCapture.open(cameraId)) {
          if(ctx.mVerbose) {
            SPDLOG_INFO("Failed to open video stream '{}'", ctx.mFilename);
          }
          return std::nullopt;
        }
      } catch(std::exception& e) {
        return std::nullopt;
      }
      return makeVideoCapturePlan(videoCapture, ctx);
    }));

    // Add some type conversion functions.
    // They don't have a loss of  1 as we lose range information.
    // Each returns a deep copy: 'img' is destroyed when the converter returns, and in a conversion chain
    // it may be the only reference to an intermediate image, so a view of it would dangle.

    [[maybe_unused]] bool g_reg = registerConversion([](Array<uint8_t, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg1 = registerConversion([](Array<int8_t, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg2 = registerConversion([](Array<uint16_t, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg3 = registerConversion([](Array<int16_t, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg4 = registerConversion([](Array<int32_t, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg5 = registerConversion([](Array<float, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg6 = registerConversion([](Array<double, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    [[maybe_unused]] bool g_reg7 = registerConversion([](Array<PixelBGR8, 2> img) -> cv::Mat { return toCvMat(img).clone(); }, 0.95f);
    // Direct RGB8 -> cv::Mat (BGR swap): without this the converter finds a CHAIN through
    // greyscale (PixelRGB8 -> uint8 -> cv::Mat) and every saved colour image silently loses
    // its chroma (found via all-grey surface textures whose in-memory data was colour).
    [[maybe_unused]] bool g_reg8 = registerConversion([](Array<PixelRGB8, 2> img) -> cv::Mat {
      return toCvMat(img);// BGR deep copy: safe past img's lifetime
    }, 0.98f);
    // Alpha and 16-bit colour, so saving them doesn't drop alpha or bits.
    [[maybe_unused]] bool g_reg9 = registerConversion([](Array<PixelRGBA8, 2> img) -> cv::Mat { return toCvMat(img); }, 0.98f);
    [[maybe_unused]] bool g_reg11 = registerConversion([](Array<PixelRGB16, 2> img) -> cv::Mat { return toCv16Colour(img); }, 0.98f);
    [[maybe_unused]] bool g_reg12 = registerConversion([](Array<PixelRGBA16, 2> img) -> cv::Mat { return toCv16Colour(img); }, 0.98f);

  }// namespace
}// namespace Ravl2