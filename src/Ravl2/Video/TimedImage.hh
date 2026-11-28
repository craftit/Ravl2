//
// An image with the time it was captured, for reading video and cameras through RavlIO with timestamps.
//

#pragma once

#include <any>
#include <functional>
#include <memory>
#include <optional>
#include <typeindex>

#include "Ravl2/IO/StreamInput.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::Video
{
  //! @brief An image with its timestamp and frame id.
  //!
  //! Read video or a camera with timestamps by asking RavlIO for this type instead of the bare image:
  //! @code
  //! auto camera = openInputStream<Video::TimedImage<Array<PixelRGB8, 2>>>("camera:///dev/video8?latest=1");
  //! auto frame = camera.get();
  //! use(frame.image, frame.timestamp);
  //! @endcode
  //! The image is converted as for a bare-image stream. For files the timestamp is the frame's presentation
  //! time; for V4L2 capture it is the kernel's capture time (wall clock, microseconds), not the time the frame
  //! was read. ImageT must be registered with registerTimedImageType(); the common image types are.
  template <typename ImageT>
  struct TimedImage {
    ImageT image;
    MediaTime timestamp {0};//!< Presentation or capture time
    StreamItemId id {};     //!< The frame's id in its stream
  };

  namespace detail
  {
    //! Makes a stream of TimedImage<ImageT> from a source of frames and a conversion of their images to ImageT.
    using MakeTimedStreamT = std::function<std::shared_ptr<StreamInputBase>(std::function<std::shared_ptr<Frame>()> nextFrame,
                                                                             std::function<std::any(std::any)> convertImage)>;
    struct TimedImageType {
      const std::type_info *image;//!< ImageT
      MakeTimedStreamT makeStream;
    };

    //! Add TimedImage<ImageT> (identified by 'timedType') to the registry; true if it wasn't there.
    bool addTimedImageType(std::type_index timedType, TimedImageType entry);
  }// namespace detail

  //! The registered entry for a TimedImage type, or null if 'type' isn't one.
  [[nodiscard]] const detail::TimedImageType *findTimedImageType(std::type_index type);

  //! @brief Allow openInputStream<TimedImage<ImageT>>() for an image type. The common types (RGB, RGBA, BGR,
  //! grey, YUV 4:2:0) are registered by the Video library; call this for others, once, before opening.
  template <typename ImageT>
  bool registerTimedImageType()
  {
    return detail::addTimedImageType(
      typeid(TimedImage<ImageT>),
      detail::TimedImageType {&typeid(ImageT), [](std::function<std::shared_ptr<Frame>()> nextFrame, std::function<std::any(std::any)> convertImage) {
                                return std::static_pointer_cast<StreamInputBase>(std::make_shared<StreamInputCall<TimedImage<ImageT>>>(
                                  [nextFrame = std::move(nextFrame), convertImage = std::move(convertImage)](std::streampos &) -> std::optional<TimedImage<ImageT>> {
                                    const std::shared_ptr<Frame> frame = nextFrame();
                                    if(!frame)
                                      return std::nullopt;
                                    std::any image = frame->frameData();
                                    if(convertImage)
                                      image = convertImage(std::move(image));
                                    return TimedImage<ImageT> {std::any_cast<ImageT>(std::move(image)), frame->timestamp(), frame->id()};
                                  }));
                              }});
  }

}// namespace Ravl2::Video
