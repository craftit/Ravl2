//
// MJPEG frames decoded straight to RGB with libjpeg(-turbo).
//

#include "Ravl2/Video/JpegFrameDecoder.hh"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <spdlog/spdlog.h>

#ifdef RAVL2_VIDEO_HAVE_JPEG
#include <jpeglib.h>
#endif

namespace Ravl2::Video
{
#ifdef RAVL2_VIDEO_HAVE_JPEG
  namespace
  {
    //! libjpeg's default error_exit ends the program; throw instead (libjpeg has unwind tables on our targets).
    [[noreturn]] void throwJpegError(j_common_ptr cinfo)
    {
      std::array<char, JMSG_LENGTH_MAX> msg {};
      (*cinfo->err->format_message)(cinfo, msg.data());
      throw std::runtime_error(std::string("libjpeg: ") + msg.data());
    }

    //! Webcams' frames often carry small defects libjpeg warns about; keep them out of the normal log.
    void logJpegMessage(j_common_ptr cinfo)
    {
      std::array<char, JMSG_LENGTH_MAX> msg {};
      (*cinfo->err->format_message)(cinfo, msg.data());
      SPDLOG_DEBUG("libjpeg: {}", msg.data());
    }

    struct DecompressGuard {
      jpeg_decompress_struct *cinfo;
      ~DecompressGuard()
      {
        jpeg_destroy_decompress(cinfo);
      }
    };
  }// namespace

  bool haveJpegToRgb()
  {
    return true;
  }

  std::optional<Array<PixelRGB8, 2>> decodeJpegToRgb(std::span<const uint8_t> data)
  {
    if(data.empty())
      return std::nullopt;
    jpeg_decompress_struct cinfo {};
    jpeg_error_mgr jerr {};
    cinfo.err = jpeg_std_error(&jerr);
    jerr.error_exit = throwJpegError;
    jerr.output_message = logJpegMessage;
    try {
      jpeg_create_decompress(&cinfo);
      DecompressGuard guard {&cinfo};
      jpeg_mem_src(&cinfo, data.data(), data.size());
      if(jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK)
        return std::nullopt;
      cinfo.out_color_space = JCS_RGB;
      cinfo.dct_method = JDCT_ISLOW;
      cinfo.do_fancy_upsampling = TRUE;// interpolated chroma, at the JPEG sample positions
      jpeg_start_decompress(&cinfo);
      if(cinfo.output_components != 3)
        return std::nullopt;
      const int width = static_cast<int>(cinfo.output_width);
      const int height = static_cast<int>(cinfo.output_height);
      static_assert(sizeof(PixelRGB8) == 3, "RGB8 pixels are decoded in place");
      Array<PixelRGB8, 2> image(IndexRange<2>({{0, height - 1}, {0, width - 1}}));
      while(cinfo.output_scanline < cinfo.output_height) {
        const int row = static_cast<int>(cinfo.output_scanline);
        JSAMPROW rowPointer = reinterpret_cast<JSAMPROW>(&image[row][0]);
        jpeg_read_scanlines(&cinfo, &rowPointer, 1);
      }
      jpeg_finish_decompress(&cinfo);
      return image;
    } catch(const std::exception &e) {
      SPDLOG_DEBUG("MJPEG frame not decoded: {}", e.what());
      return std::nullopt;
    }
  }
#else
  bool haveJpegToRgb()
  {
    return false;
  }

  std::optional<Array<PixelRGB8, 2>> decodeJpegToRgb(std::span<const uint8_t>)
  {
    return std::nullopt;
  }
#endif

}// namespace Ravl2::Video
