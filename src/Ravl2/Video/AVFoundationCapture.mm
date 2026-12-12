//
// Native macOS camera capture through AVFoundation (compiled as Objective-C++ with ARC, macOS only).
//

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include "Ravl2/Video/AVFoundationCapture.hh"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "Ravl2/Pixel/PixelPlane.hh"

namespace Ravl2::Video
{
  namespace
  {
    std::string toStdString(NSString *text)
    {
      return text != nil ? std::string([text UTF8String]) : std::string();
    }

    std::string fourCC(FourCharCode code)
    {
      std::string text;
      for(int shift = 24; shift >= 0; shift -= 8) {
        const char c = char((code >> shift) & 0xff);
        text += (c >= 32 && c < 127) ? c : '?';
      }
      return text;
    }

    //! Video cameras, in AVFoundation's order: built-in, external (USB) and Continuity cameras.
    NSArray<AVCaptureDevice *> *videoDevices()
    {
      NSMutableArray<AVCaptureDeviceType> *types = [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
      if(@available(macOS 14.0, *)) {
        [types addObject:AVCaptureDeviceTypeExternal];
        // Continuity Cameras (an iPhone) only for programs whose Info.plist allows them; asking without it logs a
        // warning on every listing and finds none.
        if([[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSCameraUseContinuityCameraDeviceType"] != nil)
          [types addObject:AVCaptureDeviceTypeContinuityCamera];
      } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
      }
      AVCaptureDeviceDiscoverySession *discovery =
        [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                               mediaType:AVMediaTypeVideo
                                                                position:AVCaptureDevicePositionUnspecified];
      return discovery.devices;
    }

    //! The camera 'device' names: "" for the first, an index, a unique id or a name.
    AVCaptureDevice *findDevice(const std::string &device)
    {
      NSArray<AVCaptureDevice *> *devices = videoDevices();
      if(devices.count == 0)
        return nil;
      if(device.empty())
        return devices[0];
      if(device.find_first_not_of("0123456789") == std::string::npos) {
        const auto index = std::stoul(device);
        return index < devices.count ? devices[index] : nil;
      }
      for(AVCaptureDevice *d in devices)
        if(toStdString(d.uniqueID) == device || toStdString(d.localizedName) == device)
          return d;
      return nil;
    }

    CMVideoDimensions dimensionsOf(AVCaptureDeviceFormat *format)
    {
      return CMVideoFormatDescriptionGetDimensions(format.formatDescription);
    }

    std::vector<std::pair<float, float>> rateRangesOf(AVCaptureDeviceFormat *format)
    {
      std::vector<std::pair<float, float>> ranges;
      for(AVFrameRateRange *range in format.videoSupportedFrameRateRanges)
        ranges.emplace_back(float(range.minFrameRate), float(range.maxFrameRate));
      return ranges;
    }

    bool isVideoRange420(FourCharCode code)
    {
      return code == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    }

    bool isFullRange420(FourCharCode code)
    {
      return code == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
    }

    //! Frames from the capture queue to next(), with the camera's state.
    class FrameQueue
    {
    public:
      explicit FrameQueue(std::size_t capacity) : mCapacity(std::max<std::size_t>(capacity, 1)) {}

      //! From the capture queue. When full, the oldest frame goes, as a camera's own buffers would.
      void push(std::shared_ptr<Frame> frame)
      {
        {
          std::lock_guard lock(mMutex);
          if(mFrames.size() >= mCapacity) {
            mFrames.pop_front();
            ++mDropped;
          }
          mFrames.push_back(std::move(frame));
        }
        mReady.notify_one();
      }

      void fail(std::string why)
      {
        {
          std::lock_guard lock(mMutex);
          if(mFailure.empty())
            mFailure = std::move(why);
        }
        mReady.notify_all();
      }

      //! The next frame, waiting up to 'timeout' seconds (0: forever); null on timeout or failure, with 'why' set.
      std::shared_ptr<Frame> pop(float timeout, std::string &why)
      {
        std::unique_lock lock(mMutex);
        auto ready = [this] { return !mFrames.empty() || !mFailure.empty(); };
        if(timeout > 0) {
          if(!mReady.wait_for(lock, std::chrono::duration<float>(timeout), ready)) {
            why = fmt::format("delivered no frame for {} s", timeout);
            return nullptr;
          }
        } else {
          mReady.wait(lock, ready);
        }
        if(!mFrames.empty()) {
          auto frame = std::move(mFrames.front());
          mFrames.pop_front();
          return frame;
        }
        why = mFailure;
        return nullptr;
      }

      [[nodiscard]] std::size_t dropped() const
      {
        std::lock_guard lock(mMutex);
        return mDropped;
      }

    private:
      mutable std::mutex mMutex;
      std::condition_variable mReady;
      std::deque<std::shared_ptr<Frame>> mFrames;
      std::size_t mCapacity;
      std::size_t mDropped = 0;
      std::string mFailure;
    };

    //! Makes a frame from a camera buffer (on the capture queue).
    using FrameMakerT = std::function<std::shared_ptr<Frame>(CVPixelBufferRef, MediaTime, StreamItemId)>;

    //! A frame maker delivering YCbCr420Image<uint8_t, family>: the planes copied out (holding the camera's buffers
    //! stalls it), chroma moved if the buffer says it's elsewhere, and the matrix converted if tagged otherwise.
    template <YCbCrFamily family>
    FrameMakerT makeFrameMaker(std::string camera)
    {
      constexpr bool hd = family == YCbCrFamily::BT709 || family == YCbCrFamily::BT709Limited;
      constexpr bool limited = family == YCbCrFamily::BT601Limited || family == YCbCrFamily::BT709Limited;
      constexpr YCbCrFamily other = hd ? (limited ? YCbCrFamily::BT601Limited : YCbCrFamily::BT601)
                                       : (limited ? YCbCrFamily::BT709Limited : YCbCrFamily::BT709);
      auto warned = std::make_shared<std::atomic<bool>>(false);
      return [camera = std::move(camera), warned](CVPixelBufferRef buffer, MediaTime time, StreamItemId id) -> std::shared_ptr<Frame> {
        if(CVPixelBufferGetPlaneCount(buffer) < 2)
          return nullptr;
        const int width = int(CVPixelBufferGetWidth(buffer));
        const int height = int(CVPixelBufferGetHeight(buffer));
        if(width <= 0 || height <= 0)
          return nullptr;
        using ImageT = YCbCr420Image<uint8_t, family>;
        ImageT image(IndexRange<2>({{0, height - 1}, {0, width - 1}}));
        if(CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
          return nullptr;
        const auto *luma = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(buffer, 0));
        const auto *chroma = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(buffer, 1));
        const bool sizesFit = int(CVPixelBufferGetWidthOfPlane(buffer, 1)) >= image.template plane<1>().data().range(1).size()
                              && int(CVPixelBufferGetHeightOfPlane(buffer, 1)) >= image.template plane<1>().data().range(0).size();
        if(luma != nullptr && chroma != nullptr && sizesFit) {
          detail::copyRows(image.template plane<0>().data(), luma, CVPixelBufferGetBytesPerRowOfPlane(buffer, 0));
          detail::splitInterleavedChroma(image.template plane<1>().data(), image.template plane<2>().data(), chroma,
                                         CVPixelBufferGetBytesPerRowOfPlane(buffer, 1));
        }
        CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
        if(luma == nullptr || chroma == nullptr || !sizesFit)
          return nullptr;

        // Chroma tagged somewhere other than where the type puts it: moved there.
        if(CFTypeRef location = CVBufferCopyAttachment(buffer, kCVImageBufferChromaLocationTopFieldKey, nullptr)) {
          std::string where;
          if(CFGetTypeID(location) == CFStringGetTypeID())
            where = toStdString((__bridge NSString *)location);
          CFRelease(location);
          if(const auto actual = detail::chromaFractionFromCoreVideo(where)) {
            using ChromaT = std::remove_cvref_t<decltype(image.template plane<1>())>;
            bool differs = false;
            for(unsigned d = 0; d < 2; ++d)
              if((*actual)[d] * float(ChromaT::getScale(d) - 1) != ChromaT::sampleOffset(d))
                differs = true;
            if(differs)
              image = moveChromaSamples(image, *actual);
          }
        }

        // The other matrix: converted to the delivered one.
        if(CFTypeRef matrix = CVBufferCopyAttachment(buffer, kCVImageBufferYCbCrMatrixKey, nullptr)) {
          const bool is709 = CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
          const bool is601 = CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4) || CFEqual(matrix, kCVImageBufferYCbCrMatrix_SMPTE_240M_1995);
          CFRelease(matrix);
          if((hd && is601) || (!hd && is709)) {
            if(!warned->exchange(true))
              SPDLOG_INFO("Camera '{}' tags its frames {}; converting them to {}", camera, is709 ? "BT.709" : "BT.601", hd ? "BT.709" : "BT.601");
            // The same samples, typed as what they are.
            YCbCr420Image<uint8_t, other> tagged(image.range());
            tagged.template plane<0>().data() = image.template plane<0>().data();
            tagged.template plane<1>().data() = image.template plane<1>().data();
            tagged.template plane<2>().data() = image.template plane<2>().data();
            ImageT converted(image.range());
            convertYCbCrFamily<uint8_t, family, other>(converted, tagged);
            image = converted;
          }
        }
        return std::make_shared<FrameData<ImageT>>(std::move(image), id, time, StreamType::Video);
      };
    }

    //! A frame maker delivering Array<PixelRGB8, 2> from the camera's BGRA (converted by macOS, which knows the
    //! camera's matrix and range): the bytes swapped as they are copied.
    FrameMakerT makeRgbMaker()
    {
      return [](CVPixelBufferRef buffer, MediaTime time, StreamItemId id) -> std::shared_ptr<Frame> {
        if(CVPixelBufferGetPixelFormatType(buffer) != kCVPixelFormatType_32BGRA)
          return nullptr;
        const int width = int(CVPixelBufferGetWidth(buffer));
        const int height = int(CVPixelBufferGetHeight(buffer));
        if(width <= 0 || height <= 0)
          return nullptr;
        Array<PixelRGB8, 2> image(IndexRange<2>({{0, height - 1}, {0, width - 1}}));
        if(CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
          return nullptr;
        const auto *base = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(buffer));
        const std::size_t stride = CVPixelBufferGetBytesPerRow(buffer);
        if(base != nullptr) {
          for(int r = 0; r < height; ++r) {
            const uint8_t *src = base + std::size_t(r) * stride;
            PixelRGB8 *dst = &image[r][0];
            for(int c = 0; c < width; ++c, src += 4)
              dst[c] = PixelRGB8(src[2], src[1], src[0]);
          }
        }
        CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
        if(base == nullptr)
          return nullptr;
        return std::make_shared<FrameData<Array<PixelRGB8, 2>>>(std::move(image), id, time, StreamType::Video);
      };
    }

    //! The camera's YCbCr matrix tag on 'buffer': 709, 601, or 0 if it has none.
    int matrixTag(CVPixelBufferRef buffer)
    {
      int tag = 0;
      if(CFTypeRef matrix = CVBufferCopyAttachment(buffer, kCVImageBufferYCbCrMatrixKey, nullptr)) {
        if(CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2))
          tag = 709;
        else if(CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4) || CFEqual(matrix, kCVImageBufferYCbCrMatrix_SMPTE_240M_1995))
          tag = 601;
        CFRelease(matrix);
      }
      return tag;
    }

    //! The frame maker, set once the delivered type is known. Until then frames are dropped, and the first one's
    //! matrix tag is kept, so 4:2:0 can be delivered in the matrix the camera uses.
    class MakerSlot
    {
    public:
      //! On the capture queue: the frame, or null before a maker is set.
      std::shared_ptr<Frame> make(CVPixelBufferRef buffer, MediaTime time, StreamItemId id)
      {
        FrameMakerT maker;
        {
          std::lock_guard lock(mMutex);
          if(!mMaker) {
            if(!mFirstTag) {
              mFirstTag = matrixTag(buffer);
              mTagged.notify_all();
            }
            return nullptr;
          }
          maker = mMaker;
        }
        return maker(buffer, time, id);
      }

      void set(FrameMakerT maker)
      {
        std::lock_guard lock(mMutex);
        mMaker = std::move(maker);
      }

      //! The first frame's matrix tag (709, 601 or 0), waiting up to 'timeout' seconds (0: forever) for it.
      std::optional<int> firstTag(float timeout)
      {
        std::unique_lock lock(mMutex);
        auto have = [this] { return mFirstTag.has_value(); };
        if(timeout > 0)
          mTagged.wait_for(lock, std::chrono::duration<float>(timeout), have);
        else
          mTagged.wait(lock, have);
        return mFirstTag;
      }

    private:
      std::mutex mMutex;
      std::condition_variable mTagged;
      FrameMakerT mMaker;
      std::optional<int> mFirstTag;
    };
  }// namespace
}// namespace Ravl2::Video

//! Receives the camera's frames on the capture queue.
@interface RavlCaptureDelegate : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
- (instancetype)initWithQueue:(std::shared_ptr<Ravl2::Video::FrameQueue>)queue maker:(std::shared_ptr<Ravl2::Video::MakerSlot>)maker;
@end

@implementation RavlCaptureDelegate {
  std::shared_ptr<Ravl2::Video::FrameQueue> _queue;
  std::shared_ptr<Ravl2::Video::MakerSlot> _maker;
  Ravl2::Video::StreamItemId _count;
}

- (instancetype)initWithQueue:(std::shared_ptr<Ravl2::Video::FrameQueue>)queue maker:(std::shared_ptr<Ravl2::Video::MakerSlot>)maker
{
  self = [super init];
  if(self != nil) {
    _queue = std::move(queue);
    _maker = std::move(maker);
    _count = 0;
  }
  return self;
}

- (void)captureOutput:(AVCaptureOutput *)output
  didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
         fromConnection:(AVCaptureConnection *)connection
{
  (void)output;
  (void)connection;
  try {
    CVImageBufferRef buffer = CMSampleBufferGetImageBuffer(sampleBuffer);
    if(buffer == nullptr)
      return;
    const CMTime pts = CMTimeConvertScale(CMSampleBufferGetPresentationTimeStamp(sampleBuffer), 1000000, kCMTimeRoundingMethod_RoundHalfAwayFromZero);
    const Ravl2::Video::MediaTime time((pts.flags & kCMTimeFlags_Valid) != 0 ? pts.value : 0);
    if(auto frame = _maker->make(buffer, time, _count))
    {
      ++_count;
      _queue->push(std::move(frame));
    }
  } catch(const std::exception &e) {
    SPDLOG_ERROR("Camera frame dropped: {}", e.what());
  } catch(...) {
    SPDLOG_ERROR("Camera frame dropped: unknown exception");
  }
}
@end

namespace Ravl2::Video
{
  struct AVFoundationCapture::Impl {
    AVCaptureSession *session = nil;
    AVCaptureDevice *device = nil;
    AVCaptureVideoDataOutput *output = nil;
    RavlCaptureDelegate *delegate = nil;
    dispatch_queue_t queue = nil;
    id disconnectObserver = nil;
    id errorObserver = nil;
    std::shared_ptr<FrameQueue> frames;
    std::shared_ptr<MakerSlot> maker;
    const std::type_info *type = &typeid(void);
    std::string name;
    int width = 0;
    int height = 0;
    float frameRate = 0;
    float timeout = 5.0f;
    bool stalled = false;

    ~Impl()
    {
      stop();
    }

    void stop()
    {
      if(disconnectObserver != nil)
        [[NSNotificationCenter defaultCenter] removeObserver:disconnectObserver];
      if(errorObserver != nil)
        [[NSNotificationCenter defaultCenter] removeObserver:errorObserver];
      disconnectObserver = nil;
      errorObserver = nil;
      if(session != nil && session.isRunning)
        [session stopRunning];
      if(output != nil)
        [output setSampleBufferDelegate:nil queue:nil];
      // Let a frame being delivered finish before the delegate goes.
      if(queue != nil)
        dispatch_sync(queue, ^{
                      });
      session = nil;
      output = nil;
      delegate = nil;
      device = nil;
      queue = nil;
    }
  };

  namespace
  {
    //! Camera access: granted, or asked for (the system shows its prompt; waits up to a minute for an answer).
    bool haveCameraAccess()
    {
      const AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
      if(status == AVAuthorizationStatusAuthorized)
        return true;
      if(status != AVAuthorizationStatusNotDetermined)
        return false;
      auto granted = std::make_shared<std::atomic<bool>>(false);
      dispatch_semaphore_t answered = dispatch_semaphore_create(0);
      [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                               completionHandler:^(BOOL ok) {
                                 granted->store(ok);
                                 dispatch_semaphore_signal(answered);
                               }];
      dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, int64_t(60) * int64_t(NSEC_PER_SEC)));
      return granted->load();
    }

    //! The format for the request: the size asked for (else the camera's current one) at a rate it can run, the
    //! camera's own 4:2:0 formats first. 'range' is set to the rate range holding the rate.
    AVCaptureDeviceFormat *chooseFormat(AVCaptureDevice *device, const DeviceParameters &params, AVFrameRateRange *__strong &range)
    {
      const CMVideoDimensions current = dimensionsOf(device.activeFormat);
      const int wantWidth = params.width > 0 ? params.width : current.width;
      const int wantHeight = params.width > 0 ? params.height : current.height;
      auto rank = [](AVCaptureDeviceFormat *format) {
        const FourCharCode code = CMFormatDescriptionGetMediaSubType(format.formatDescription);
        return isVideoRange420(code) ? 0 : isFullRange420(code) ? 1 : 2;
      };
      AVCaptureDeviceFormat *best = nil;
      AVFrameRateRange *bestRange = nil;
      // The current format first, so a request it meets changes nothing.
      NSMutableArray<AVCaptureDeviceFormat *> *formats = [NSMutableArray arrayWithObject:device.activeFormat];
      [formats addObjectsFromArray:device.formats];
      for(AVCaptureDeviceFormat *format in formats) {
        const CMVideoDimensions size = dimensionsOf(format);
        if(size.width != wantWidth || size.height != wantHeight)
          continue;
        AVFrameRateRange *found = nil;
        if(params.frameRate > 0) {
          const auto ranges = rateRangesOf(format);
          const auto index = detail::rateRangeFor(ranges, params.frameRate);
          if(!index)
            continue;
          found = format.videoSupportedFrameRateRanges[*index];
        }
        if(best == nil || rank(format) < rank(best)) {
          best = format;
          bestRange = found;
        }
      }
      range = bestRange;
      return best;
    }

    //! The frame duration for 'fps' inside 'range': the range's own end when it is that rate (cameras' 15 can be
    //! 1/15.000015 s, and anything outside the range is refused), else 1/fps.
    CMTime frameDurationFor(AVFrameRateRange *range, float fps)
    {
      if(std::abs(range.maxFrameRate - double(fps)) < 0.01)
        return range.minFrameDuration;
      if(std::abs(range.minFrameRate - double(fps)) < 0.01)
        return range.maxFrameDuration;
      CMTime duration = CMTimeMake(1000000, int32_t(std::lround(double(fps) * 1000000.0)));
      if(CMTimeCompare(duration, range.minFrameDuration) < 0)
        duration = range.minFrameDuration;
      if(CMTimeCompare(duration, range.maxFrameDuration) > 0)
        duration = range.maxFrameDuration;
      return duration;
    }

    template <YCbCrFamily family>
    std::pair<FrameMakerT, const std::type_info *> makerFor(const std::string &camera)
    {
      return {makeFrameMaker<family>(camera), &typeid(YCbCr420Image<uint8_t, family>)};
    }
  }// namespace

  AVFoundationCapture::AVFoundationCapture(const DeviceParameters &params)
      : mImpl(std::make_unique<Impl>())
  {
    @autoreleasepool {
      auto &impl = *mImpl;
      impl.timeout = params.readTimeout;
      impl.device = findDevice(params.devicePath);
      if(impl.device == nil)
        throw std::invalid_argument(fmt::format("No camera '{}'. Attached cameras:\n{}", params.devicePath,
                                                describeCaptureDevices(listMacCaptureDevices())));
      impl.name = toStdString(impl.device.localizedName);
      if(!params.pixelFormat.empty() && params.pixelFormat != "nv12" && params.pixelFormat != "bgra")
        throw std::invalid_argument(fmt::format("Camera '{}': native capture takes format nv12 or bgra, not {}", impl.name, params.pixelFormat));
      // BGRA (converted by macOS, and swapped to RGB as it's copied) for readers that want RGB; else the camera's 4:2:0.
      const bool rgbOut = params.pixelFormat == "bgra" || (params.pixelFormat.empty() && params.preferRgb);

      AVFrameRateRange *range = nil;
      AVCaptureDeviceFormat *format = chooseFormat(impl.device, params, range);
      if(format == nil) {
        const std::string wanted = (params.width > 0 ? fmt::format("size={}x{} ", params.width, params.height) : std::string())
                                   + (params.frameRate > 0 ? fmt::format("fps={:g}", params.frameRate) : std::string());
        throw std::invalid_argument(fmt::format("Camera '{}' doesn't support {}. It offers:\n{}", impl.name, wanted,
                                                describeCaptureModes(listMacCaptureModes(params.devicePath))));
      }
      if(!haveCameraAccess())
        throw std::runtime_error(fmt::format("Camera '{}': access refused. Allow this program (or its terminal) in "
                                             "System Settings > Privacy & Security > Camera.", impl.name));

      const CMVideoDimensions size = dimensionsOf(format);
      impl.width = size.width;
      impl.height = size.height;
      const FourCharCode native = CMFormatDescriptionGetMediaSubType(format.formatDescription);
      const bool fullRange = isFullRange420(native);
      impl.maker = std::make_shared<MakerSlot>();
      if(rgbOut) {
        impl.maker->set(makeRgbMaker());
        impl.type = &typeid(Array<PixelRGB8, 2>);
      }
      impl.frames = std::make_shared<FrameQueue>(std::size_t(std::max(params.bufferCount, 1)));

      NSError *error = nil;
      AVCaptureDeviceInput *input = [AVCaptureDeviceInput deviceInputWithDevice:impl.device error:&error];
      if(input == nil)
        throw std::runtime_error(fmt::format("Camera '{}' can't be opened: {}", impl.name, toStdString(error.localizedDescription)));

      impl.session = [[AVCaptureSession alloc] init];
      [impl.session beginConfiguration];
      if(![impl.session canAddInput:input]) {
        [impl.session commitConfiguration];
        throw std::runtime_error(fmt::format("Camera '{}' can't be added to a capture session (in use?)", impl.name));
      }
      [impl.session addInput:input];

      impl.output = [[AVCaptureVideoDataOutput alloc] init];
      impl.output.alwaysDiscardsLateVideoFrames = YES;
      const OSType outputFormat = rgbOut      ? kCVPixelFormatType_32BGRA
                                  : fullRange ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
                                              : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
      impl.output.videoSettings = @{(__bridge NSString *)kCVPixelBufferPixelFormatTypeKey : @(outputFormat)};
      impl.queue = dispatch_queue_create("ravl2.camera", DISPATCH_QUEUE_SERIAL);
      impl.delegate = [[RavlCaptureDelegate alloc] initWithQueue:impl.frames maker:impl.maker];
      [impl.output setSampleBufferDelegate:impl.delegate queue:impl.queue];
      if(![impl.session canAddOutput:impl.output]) {
        [impl.session commitConfiguration];
        impl.stop();
        throw std::runtime_error(fmt::format("Camera '{}': can't add a video output", impl.name));
      }
      [impl.session addOutput:impl.output];

      // Format and rate are set with the device locked, and it stays locked until the session runs: starting a
      // session otherwise resets them to its preset's.
      if(![impl.device lockForConfiguration:&error]) {
        [impl.session commitConfiguration];
        impl.stop();
        throw std::runtime_error(fmt::format("Camera '{}' can't be configured: {}", impl.name, toStdString(error.localizedDescription)));
      }
      std::string configureError;
      @try {
        impl.device.activeFormat = format;
        if(params.frameRate > 0 && range != nil) {
          const CMTime duration = frameDurationFor(range, params.frameRate);
          impl.device.activeVideoMinFrameDuration = duration;
          impl.device.activeVideoMaxFrameDuration = duration;
          impl.frameRate = float(double(duration.timescale) / double(duration.value));
        }
      } @catch(NSException *exception) {
        configureError = toStdString(exception.reason);
      }
      [impl.session commitConfiguration];
      if(configureError.empty())
        [impl.session startRunning];
      [impl.device unlockForConfiguration];
      if(!configureError.empty()) {
        impl.stop();
        throw std::runtime_error(fmt::format("Camera '{}' refused its settings: {}", impl.name, configureError));
      }

      // Unplugging or a session failure ends the stream now rather than at the read timeout.
      std::weak_ptr<FrameQueue> weakFrames = impl.frames;
      impl.disconnectObserver = [[NSNotificationCenter defaultCenter]
        addObserverForName:AVCaptureDeviceWasDisconnectedNotification
                    object:impl.device
                     queue:nil
                usingBlock:^(NSNotification *note) {
                  (void)note;
                  if(auto f = weakFrames.lock())
                    f->fail("was disconnected");
                }];
      impl.errorObserver = [[NSNotificationCenter defaultCenter]
        addObserverForName:AVCaptureSessionRuntimeErrorNotification
                    object:impl.session
                     queue:nil
                usingBlock:^(NSNotification *note) {
                  NSError *runtimeError = note.userInfo[AVCaptureSessionErrorKey];
                  if(auto f = weakFrames.lock())
                    f->fail("failed: " + toStdString(runtimeError.localizedDescription));
                }];
      if(impl.frameRate <= 0) {
        // Left at the camera's default: report the rate it runs at.
        const CMTime duration = impl.device.activeVideoMinFrameDuration;
        if((duration.flags & kCMTimeFlags_Valid) != 0 && duration.value > 0)
          impl.frameRate = float(double(duration.timescale) / double(duration.value));
      }
      if(!impl.session.isRunning)
        SPDLOG_WARN("Camera '{}': capture session didn't start", impl.name);

      // macOS runs Reactions' gesture, face and object models inside every program using a camera while Reactions
      // are on for it: about 9-11% of a core at 640x480 15 fps on a MacBook, many times what reading costs. The work
      // ran with reactionEffectsEnabled on and gestures off, so either counts. Say so once; a program can't turn
      // it off (an app bundle can default it off with NSCameraReactionEffectGesturesEnabledDefault).
      if(@available(macOS 14.0, *)) {
        static std::atomic<bool> told {false};
        if((AVCaptureDevice.reactionEffectsEnabled || AVCaptureDevice.reactionEffectGesturesEnabled) && !told.exchange(true))
          SPDLOG_INFO("macOS Reactions are on for this program and may cost CPU on every camera frame; see Video Effects in "
                      "Control Centre while the camera is in use (it may show the terminal's settings rather than this program's)");
      }

      // 4:2:0 in the matrix the camera tags its frames with (the FaceTime camera tags even 640x480 BT.709);
      // untagged, BT.709 from 720 lines up, else BT.601.
      if(!rgbOut) {
        const auto tag = impl.maker->firstTag(impl.timeout);
        if(!tag) {
          impl.stop();
          throw std::runtime_error(fmt::format("Camera '{}' delivered no frame within {} s", impl.name, impl.timeout));
        }
        const bool is709 = *tag == 709 || (*tag == 0 && impl.height >= 720);
        auto [maker, type] = is709 ? (fullRange ? makerFor<YCbCrFamily::BT709>(impl.name) : makerFor<YCbCrFamily::BT709Limited>(impl.name))
                                   : (fullRange ? makerFor<YCbCrFamily::BT601>(impl.name) : makerFor<YCbCrFamily::BT601Limited>(impl.name));
        impl.maker->set(std::move(maker));
        impl.type = type;
      }
      SPDLOG_DEBUG("Camera '{}' open: {}x{} {} at {:g} fps", impl.name, impl.width, impl.height, fourCC(native), impl.frameRate);
    }
  }

  AVFoundationCapture::~AVFoundationCapture()
  {
    @autoreleasepool {
      if(mImpl)
        mImpl->stop();
    }
  }

  std::shared_ptr<Frame> AVFoundationCapture::next()
  {
    auto &impl = *mImpl;
    if(impl.stalled || !impl.frames)
      return nullptr;
    std::string why;
    auto frame = impl.frames->pop(impl.timeout, why);
    if(!frame) {
      SPDLOG_ERROR("Camera '{}' {}; giving up", impl.name, why);
      impl.stalled = true;
    }
    return frame;
  }

  const std::type_info &AVFoundationCapture::dataType() const
  {
    return *mImpl->type;
  }

  int AVFoundationCapture::width() const
  {
    return mImpl->width;
  }

  int AVFoundationCapture::height() const
  {
    return mImpl->height;
  }

  float AVFoundationCapture::frameRate() const
  {
    return mImpl->frameRate;
  }

  std::vector<CaptureDeviceIdentity> listMacCaptureDevices()
  {
    std::vector<CaptureDeviceIdentity> cameras;
    @autoreleasepool {
      NSArray<AVCaptureDevice *> *devices = videoDevices();
      for(NSUInteger i = 0; i < devices.count; ++i) {
        AVCaptureDevice *device = devices[i];
        CaptureDeviceIdentity identity;
        identity.devicePath = std::to_string(i);
        identity.name = toStdString(device.localizedName);
        identity.product = identity.name;
        identity.driver = "avfoundation";
        identity.busInfo = toStdString(device.manufacturer);
        auto [vendor, product] = detail::usbIdsFromModelId(toStdString(device.modelID));
        identity.vendorId = vendor;
        identity.productId = product;
        identity.serial = toStdString(device.uniqueID);
        identity.capture = true;
        identity.formats = {"nv12", "bgra"};// the camera's own 4:2:0, and BGRA converted by macOS
        identity.role = CaptureRole::Video;
        cameras.push_back(std::move(identity));
      }
    }
    return cameras;
  }

  std::vector<CaptureMode> listMacCaptureModes(const std::string &device)
  {
    std::vector<CaptureMode> modes;
    @autoreleasepool {
      AVCaptureDevice *camera = findDevice(device);
      if(camera == nil)
        return modes;
      // One mode per size and output format: nv12 first (the camera's own 4:2:0; its formats are the description),
      // then the same sizes as bgra (converted by macOS), the order of preference.
      for(AVCaptureDeviceFormat *format in camera.formats) {
        const CMVideoDimensions size = dimensionsOf(format);
        const std::string native = fourCC(CMFormatDescriptionGetMediaSubType(format.formatDescription));
        auto it = std::find_if(modes.begin(), modes.end(), [&](const CaptureMode &m) { return m.width == size.width && m.height == size.height; });
        if(it == modes.end()) {
          modes.push_back(CaptureMode {"nv12", "", size.width, size.height, {}, {}});
          it = std::prev(modes.end());
        }
        if(it->description.find(native) == std::string::npos)
          it->description += (it->description.empty() ? "" : " ") + native;
        for(const auto &range : rateRangesOf(format))
          if(std::find(it->frameRateRanges.begin(), it->frameRateRanges.end(), range) == it->frameRateRanges.end())
            it->frameRateRanges.push_back(range);
      }
      const std::size_t nv12Modes = modes.size();
      for(std::size_t i = 0; i < nv12Modes; ++i) {
        CaptureMode bgra = modes[i];
        bgra.format = "bgra";
        bgra.description = "converted by macOS from " + bgra.description;
        modes.push_back(std::move(bgra));
      }
    }
    return modes;
  }

}// namespace Ravl2::Video
