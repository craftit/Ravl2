
#include <any>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <fmt/format.h>
#include <spdlog/spdlog.h>
#include "Ravl2/Array.hh"
#include "Ravl2/Assert.hh"
#include "Ravl2/IndexRangeSet.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"
#include "Ravl2/IO/Cereal.hh"
#include "Ravl2/IO/InputFormat.hh"
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/OutputSequence.hh"
#include "Ravl2/IO/NumberedFiles.hh"

namespace Ravl2
{
  TEST_CASE("Conversions")
  {

    SECTION("Conversion search")
    {
      // This is a one-step conversion from int32_t to int16_t
      auto conv = typeConverterMap().find(typeid(int32_t), typeid(int16_t));
      CHECK(conv.has_value());

      // This is a two-step conversion from int64_t to int16_t
      auto conv2 = typeConverterMap().find(typeid(int64_t), typeid(int16_t));
      CHECK(conv2.has_value());

      //! This conversion does not exist
      auto conv3 = typeConverterMap().find(typeid(int16_t), typeid(std::string));
      CHECK_FALSE(conv3.has_value());
    }

    SECTION("Conversion")
    {
      // This is a one-step conversion from int32_t to int16_t
      {
        auto conv = typeConverterMap().find(typeid(int32_t), typeid(int16_t));
        CHECK(conv.has_value());

        int16_t i16 = 0x1234;
        auto result = conv->convert(std::any(i16));
        REQUIRE(result.has_value());
        auto i32 = std::any_cast<int32_t>(result);
        CHECK(i32 == int32_t(i16));
      }
      {
        auto conv = typeConverterMap().find(typeid(int64_t), typeid(int16_t));
        CHECK(conv.has_value());

        int16_t i16 = 0x1234;
        auto result = conv->convert(std::any(i16));
        REQUIRE(result.has_value());
        auto i64 = std::any_cast<int64_t>(result);
        CHECK(i64 == int64_t(i16));
      }

      {
        int16_t i16 = 0x1234;
        auto i64 = typeConvert<int64_t>(i16);
        CHECK(i64 == int64_t(i16));
      }
    }
  }

  TEST_CASE("File")
  {
    initCerealIO();

    SECTION("Binary Cereal")
    {
      // Generate a temporary file name
      std::string filename = "test_cereal.xbs";
      IndexRangeSet<2> rng({10, 10});
      nlohmann::json hints;
      hints["verbose"] = false;
      CHECK(ioSave(filename, rng, hints));

      IndexRangeSet<2> rng2;
      CHECK(ioLoad(rng2, filename, hints));
      CHECK(rng == rng2);
      // Remove the file
      CHECK(std::remove(filename.c_str()) == 0);
    }

    SECTION("Binary Cereal into a directory that does not exist fails, without throwing")
    {
      // It used to throw cereal's "Failed to write 4 bytes" from inside ioSave.
      IndexRangeSet<2> rng({10, 10});
      nlohmann::json hints;
      hints["verbose"] = false;
      bool saved = true;
      CHECK_NOTHROW(saved = ioSave("no_such_directory_for_ravl2_test/test_cereal.xbs", rng, hints));
      CHECK_FALSE(saved);
    }

    SECTION("JSON Cereal")
    {
      // Larger than the 256 bytes the format probe used to read: a truncated JSON document doesn't parse.
      const std::string filename = (std::filesystem::temp_directory_path() / "ravl2_test_cereal.json").string();
      Array<float, 2> image({12, 12});
      for(int r = 0; r < 12; ++r)
        for(int c = 0; c < 12; ++c)
          image(r, c) = float(r * 12 + c) * 0.5f;
      REQUIRE(ioSave(filename, image));
      REQUIRE(std::filesystem::file_size(filename) > 256);
      Array<float, 2> back;
      REQUIRE(ioLoad(back, filename));
      REQUIRE(back.range() == image.range());
      CHECK(back(11, 7) == image(11, 7));

      IndexRangeSet<2> rng({10, 10});
      REQUIRE(ioSave(filename, rng));
      IndexRangeSet<2> rng2;
      REQUIRE(ioLoad(rng2, filename));
      CHECK(rng == rng2);
      CHECK(std::remove(filename.c_str()) == 0);
    }
  }

  TEST_CASE("Numbered files read as one stream, from any file")
  {
    initCerealIO();
    const auto dir = std::filesystem::temp_directory_path() / fmt::format("ravl2-numbered-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(dir);
    // Files 1, 2 and 3 (none numbered 0), then a gap and 5, which isn't part of the run.
    for(int n : {1, 2, 3, 5}) {
      Array<float, 2> image({2, 3});
      fill(image, float(n));
      REQUIRE(ioSave((dir / fmt::format("frame_{:03}.json", n)).string(), image));
    }
    const std::string pattern = (dir / "frame_{:03}.json").string();
    CHECK(isNumberedFiles(pattern));
    CHECK_FALSE(isNumberedFiles((dir / "frame_001.json").string()));
    CHECK_FALSE(isNumberedFiles((dir / "frame_{}_{}.json").string()));
    CHECK(numberedFileName(pattern, 7) == (dir / "frame_007.json").string());

    auto stream = openInputStream<Array<float, 2>>(pattern);
    REQUIRE(stream.valid());
    CHECK(stream.size() == 3);
    std::vector<float> seen;
    for(auto &image : stream)
      seen.push_back(image(0, 0));
    CHECK(seen == std::vector<float> {1, 2, 3});
    // Any file, in any order, and again.
    std::streampos pos(2);
    auto third = stream.read(pos);
    REQUIRE(third.has_value());
    CHECK((*third)(1, 2) == 3.0f);
    CHECK(pos == std::streampos(3));
    pos = 0;
    CHECK(stream.read(pos).value()(0, 0) == 1.0f);
    pos = 3;
    CHECK_FALSE(stream.read(pos).has_value());// past the end

    CHECK_FALSE(openInputStream<Array<float, 2>>((dir / "none_{}.json").string()).valid());
    std::filesystem::remove_all(dir);
  }

  TEST_CASE("IO format selection")
  {
    constexpr std::string_view kProtocol = "ravl2-test";
    constexpr std::string_view kExtension = "ravl2test,ravl2alternate";
    auto makeInput = [](std::string name, std::string extension, std::string protocol, int priority, int marker) {
      return std::make_shared<InputFormatCall>(std::move(name), std::move(extension), std::move(protocol), priority,
                                               [marker](const ProbeInputContext &) -> std::optional<StreamInputPlan> {
                                                 auto stream = std::make_shared<StreamInputCall<int>>(
                                                   [marker](std::streampos &pos) -> std::optional<int> {
                                                     if(pos != std::streampos(0))
                                                       return std::nullopt;
                                                     pos += std::streamoff(1);
                                                     return marker;
                                                   });
                                                 return StreamInputPlan {stream, {}, 1.0f};
                                               });
    };
    auto makeOutput = [](std::string name, std::string extension, std::string protocol, int priority, int marker,
                         const std::shared_ptr<int> &selected) {
      return std::make_shared<OutputFormatCall>(std::move(name), std::move(extension), std::move(protocol), priority,
                                                [marker, selected](const ProbeOutputContext &) -> std::optional<StreamOutputPlan> {
                                                  auto stream = std::make_shared<StreamOutputCall<int>>(
                                                    [marker, selected](const int &, std::streampos pos) {
                                                      *selected = marker;
                                                      return pos;
                                                    });
                                                  return StreamOutputPlan {stream, {}, 1.0f};
                                                });
    };

    auto inputLow = makeInput("input-low", std::string(kExtension), std::string(kProtocol), 1, 1);
    auto inputHigh = makeInput("input-high", std::string(kExtension), std::string(kProtocol), 10, 10);
    auto inputWrongProtocol = makeInput("input-other-protocol", std::string(kExtension), "other", 100, 100);
    REQUIRE(inputFormatMap().add(inputLow));
    REQUIRE(inputFormatMap().add(inputHigh));
    REQUIRE(inputFormatMap().add(inputWrongProtocol));
    CHECK(inputHigh->supportsExtension("RAVL2ALTERNATE"));

    auto outputSelected = std::make_shared<int>(0);
    auto outputLow = makeOutput("output-low", std::string(kExtension), std::string(kProtocol), 1, 1, outputSelected);
    auto outputHigh = makeOutput("output-high", std::string(kExtension), std::string(kProtocol), 10, 10, outputSelected);
    auto outputWrongProtocol = makeOutput("output-other-protocol", std::string(kExtension), "other", 100, 100, outputSelected);
    REQUIRE(outputFormatMap().add(outputLow));
    REQUIRE(outputFormatMap().add(outputHigh));
    REQUIRE(outputFormatMap().add(outputWrongProtocol));
    CHECK(outputHigh->supportsExtension("RAVL2ALTERNATE"));

    const std::string uppercaseUrl = "ravl2-test://resource.RAVL2TEST";
    auto inputPlan = openInput(uppercaseUrl, typeid(int), nlohmann::json::object());
    REQUIRE(inputPlan.has_value());
    std::streampos inputPosition = inputPlan->mStream->beginOffset();
    auto inputValue = inputPlan->mStream->anyNext(inputPosition);
    REQUIRE(inputValue.has_value());
    CHECK(std::any_cast<int>(inputValue) == 10);

    auto outputPlan = openOutput(uppercaseUrl, typeid(int), nlohmann::json::object());
    REQUIRE(outputPlan.has_value());
    CHECK(outputPlan->mStream->anyWrite(std::any(42), 0) == std::streampos(0));
    CHECK(*outputSelected == 10);

    auto inputFallback = makeInput("input-fallback", "", std::string(kProtocol), 0, 20);
    REQUIRE(inputFormatMap().add(inputFallback));
    auto fallbackInputPlan = openInput("ravl2-test://resource.unknown", typeid(int), nlohmann::json::object());
    REQUIRE(fallbackInputPlan.has_value());
    inputPosition = fallbackInputPlan->mStream->beginOffset();
    CHECK(std::any_cast<int>(fallbackInputPlan->mStream->anyNext(inputPosition)) == 20);

    auto outputFallback = makeOutput("output-fallback", "", std::string(kProtocol), 0, 20, outputSelected);
    REQUIRE(outputFormatMap().add(outputFallback));
    auto fallbackOutputPlan = openOutput("ravl2-test://resource.unknown", typeid(int), nlohmann::json::object());
    REQUIRE(fallbackOutputPlan.has_value());
    (void)fallbackOutputPlan->mStream->anyWrite(std::any(42), 0);
    CHECK(*outputSelected == 20);
  }

  TEST_CASE("Input stream range iteration handles converted end of stream")
  {
    auto conversion = typeConverterMap().find(typeid(int64_t), typeid(int16_t));
    REQUIRE(conversion.has_value());
    auto format = std::make_shared<InputFormatCall>("converted-range", "ravl2range", "ravl2-test", 0,
                                                    [conversion](const ProbeInputContext &) -> std::optional<StreamInputPlan> {
                                                      auto stream = std::make_shared<StreamInputCall<int16_t>>(
                                                        [](std::streampos &pos) -> std::optional<int16_t> {
                                                          if(pos >= std::streampos(3))
                                                            return std::nullopt;
                                                          const auto value = static_cast<int16_t>(static_cast<std::streamoff>(pos) + 1);
                                                          pos += std::streamoff(1);
                                                          return value;
                                                        },
                                                        0, 3);
                                                      auto convert = [conversion = *conversion](std::any value) { return conversion(std::move(value)); };
                                                      return StreamInputPlan {stream, std::move(convert), conversion->conversionLoss()};
                                                    });
    REQUIRE(inputFormatMap().add(format));

    auto stream = openInputStream<int64_t>("ravl2-test://resource.ravl2range");
    REQUIRE(stream.valid());
    std::vector<int64_t> values;
    for(const auto value : stream)
      values.push_back(value);
    CHECK((values == std::vector<int64_t> {1, 2, 3}));
  }

  TEST_CASE("Input stream with the default end offset iterates until the stream ends")
  {
    // streamPosEnd() must not be 0: std::numeric_limits<std::streampos>::max() is, and made begin()==end().
    CHECK(streamPosEnd() > std::streampos(1000000));
    StreamInputCall<int> stream([](std::streampos &pos) -> std::optional<int> {
      if(pos >= std::streampos(4))
        return std::nullopt;
      const auto value = static_cast<int>(static_cast<std::streamoff>(pos));
      pos += std::streamoff(1);
      return value;
    });
    std::vector<int> values;
    for(const auto value : stream)
      values.push_back(value);
    CHECK((values == std::vector<int> {0, 1, 2, 3}));
  }

  TEST_CASE("Binary cereal stream round trips several objects")
  {
    initCerealIO();
    const std::string filename = "test_cereal_multi.xbs";
    nlohmann::json hints;
    hints["verbose"] = false;
    std::vector<Array<int, 2>> written;
    for(int i = 0; i < 3; ++i) {
      Array<int, 2> a({2 + i, 3});
      fill(a, 10 * i + 1);
      written.push_back(a);
    }
    {
      auto out = openOutputStream<Array<int, 2>>(filename, hints);
      REQUIRE(out.valid());
      for(const auto &a : written)
        out.put(a);
    }
    {
      auto in = openInputStream<Array<int, 2>>(filename, hints);
      REQUIRE(in.valid());
      std::vector<Array<int, 2>> read;
      for(const auto &a : in) {
        read.push_back(a);
        if(read.size() > 10)
          break;
      }
      REQUIRE(read.size() == written.size());
      for(size_t i = 0; i < read.size(); ++i) {
        CHECK(read[i].range() == written[i].range());
        CHECK(read[i][read[i].range().min()] == written[i][written[i].range().min()]);
      }
    }
    CHECK(std::remove(filename.c_str()) == 0);
  }

  namespace
  {
    struct ConvTestA {
      int v = 0;
    };
    struct ConvTestB {
      int v = 0;
    };
    struct ConvTestC {
      int v = 0;
    };
  }// namespace

  TEST_CASE("Type conversion search picks the least lossy chain")
  {
    // Two lossless steps A->B->C must beat one very lossy step A->C.
    registerConversion([](ConvTestA a) { return ConvTestB {a.v}; }, 1.0f);
    registerConversion([](ConvTestB b) { return ConvTestC {b.v}; }, 1.0f);
    registerConversion([](ConvTestA a) { return ConvTestC {a.v}; }, 0.1f);
    auto chain = typeConverterMap().find(typeid(ConvTestC), typeid(ConvTestA));
    REQUIRE(chain.has_value());
    CHECK(chain->size() == 2);
    CHECK(chain->conversionLoss() > 0.9f);
  }
}// namespace Ravl2