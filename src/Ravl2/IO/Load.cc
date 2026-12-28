
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/NumberedFiles.hh"
#include "Ravl2/IO/InputFormat.hh"
#include "Ravl2/IO/Url.hh"

namespace Ravl2
{

  const nlohmann::json &defaultLoadFormatHint(bool verbose)
  {
    static nlohmann::json hint;
    static nlohmann::json hint2 = {{"verbose", true}};
    if(verbose) {
      return hint2;
    }
    return hint;
  }

  std::optional<StreamInputPlan> openInput(const std::string &url, const std::type_info &type, const nlohmann::json &formatHint)
  {
    bool verbose = false;
    if(formatHint.is_object()) {
      verbose = formatHint.value("verbose", verbose);
    }
    auto parsedUrl = parseUrl(url);
    const auto &protocol = parsedUrl.mProtocol;
    const auto &rawFilename = parsedUrl.mFilename;
    const auto &ext = parsedUrl.mExtension;

    if(verbose) {
      SPDLOG_INFO("Opening input stream for file: {} Extension:'{}' Protocol:'{}' ", url, ext, protocol);
    }

    ProbeInputContext ctx(url, rawFilename, protocol, ext, formatHint, type);

    // Do we want to be verbose?
    ctx.mVerbose = verbose;

    // Numbered files (pic/{}.jpg) read as one stream.
    if(protocol == "file" && isNumberedFiles(rawFilename))
      return openNumberedFiles(ctx);

    // Should we try and read data from the file into memory?
    if(protocol == "file") {
      std::unique_ptr<std::istream> tmpStrm = std::make_unique<std::ifstream>(rawFilename);
      if(!tmpStrm->good()) {
        if(verbose) {
          SPDLOG_ERROR("Failed to open file: '{}'", rawFilename);
        }
        return std::nullopt;
      }
      ctx.mData = std::vector<uint8_t>(256);
      tmpStrm->read(reinterpret_cast<char *>(ctx.mData.data()), std::streamsize(ctx.mData.size()));
      auto numRead = tmpStrm->gcount();
      if(size_t(numRead) < ctx.mData.size() && numRead >= 0) {
        ctx.mData.resize(size_t(numRead));
      }
      if(verbose) {
        SPDLOG_INFO("Read {} bytes of from file", ctx.mData.size());
      }
      tmpStrm->seekg(0);
      ctx.mStream = std::move(tmpStrm);
    }

    return inputFormatMap().probe(ctx);
  }

  bool ioLoad(std::any &object, const std::string &url, const std::type_info &expectedType, const nlohmann::json &formatHint)
  {
    auto container = openInput(url, expectedType, formatHint);
    if(!container.has_value())
      return false;
    std::streampos pos = container.value().mStream->beginOffset();
    if(!container.value().mConversion) {
      auto tmp = container.value().mStream->anyNext(pos);
      if(!tmp.has_value()) {
        SPDLOG_ERROR("Failed to read object from stream");
        return false;
      }
      object = std::move(tmp);
      return true;
    }
    auto loaded = container.value().mStream->anyNext(pos);
    if(!loaded.has_value()) {
      SPDLOG_ERROR("Failed to read object from stream");
      return false;
    }
    auto resultAny = container.value().mConversion(loaded);
    if(!resultAny.has_value()) {
      SPDLOG_ERROR("Failed to convert object from stream");
      return false;
    }
    object = std::move(resultAny);
    return true;
  }

}// namespace Ravl2