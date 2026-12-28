#include "Ravl2/IO/NumberedFiles.hh"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <fmt/format.h>
#include <spdlog/spdlog.h>
#include "Ravl2/IO/Load.hh"

namespace Ravl2
{
  std::optional<std::string> numberedFileName(const std::string &pattern, std::int64_t number)
  {
    try {
      return fmt::format(fmt::runtime(pattern), number);
    } catch(const fmt::format_error &) {
      return std::nullopt;
    }
  }

  bool isNumberedFiles(const std::string &filename)
  {
    // One field: a '{' with a '}' after it, and no other braces.
    const auto open = filename.find('{');
    if(open == std::string::npos || std::count(filename.begin(), filename.end(), '{') != 1 || std::count(filename.begin(), filename.end(), '}') != 1)
      return false;
    if(filename.find('}') < open)
      return false;
    std::error_code ec;
    if(std::filesystem::exists(filename, ec))
      return false;
    return numberedFileName(filename, 0).has_value();
  }

  std::optional<StreamInputPlan> openNumberedFiles(const ProbeInputContext &ctx)
  {
    const std::string pattern = ctx.mFilename;
    auto exists = [&](std::int64_t n) {
      const auto name = numberedFileName(pattern, n);
      std::error_code ec;
      return name.has_value() && std::filesystem::is_regular_file(*name, ec);
    };
    std::int64_t first = 0;
    while(first < 10 && !exists(first))
      ++first;
    if(first == 10) {
      if(ctx.mVerbose)
        SPDLOG_INFO("Numbered files '{}': none numbered 0 to 9", pattern);
      return std::nullopt;
    }
    std::int64_t count = 1;
    while(exists(first + count))
      ++count;
    if(ctx.mVerbose)
      SPDLOG_INFO("Numbered files '{}': {} from {}", pattern, count, first);

    // Each file loaded as the type asked for; the stream gives std::any, passed on as it is.
    struct State {
      std::int64_t next = 0;
    };
    auto state = std::make_shared<State>();
    const std::type_info *type = &ctx.mTargetType;
    nlohmann::json hint = ctx.mFormatHint;
    auto stream = std::make_shared<StreamInputCall<std::any>>(
      [=](std::streampos &pos) -> std::optional<std::any> {
        const std::int64_t n = pos == streamPosEnd() ? state->next : std::int64_t(pos);
        if(n < 0 || n >= count)
          return std::nullopt;
        std::any object;
        const auto name = numberedFileName(pattern, first + n);
        if(!name || !ioLoad(object, *name, *type, hint)) {
          SPDLOG_WARN("Numbered files: can't read '{}'", name.value_or(pattern));
          return std::nullopt;
        }
        state->next = n + 1;
        if(pos != streamPosEnd())
          pos = std::streampos(n + 1);
        return object;
      },
      0, std::streampos(count));
    return StreamInputPlan {stream, [](std::any a) { return a; }, 1.0f};
  }
}// namespace Ravl2
