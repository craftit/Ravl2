// Tests for IO/Attributes: AttributeSet, validation, text conversion, ordering, chaining.

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/IO/StreamInput.hh"

namespace
{
  using json = nlohmann::json;
  using Ravl2::AttributeError;
  using Ravl2::AttributeSet;

  //! A camera like a Logitech StreamCam: absolute focus refused while autofocus is on. 'log' records the order
  //! values reach the "device".
  std::shared_ptr<AttributeSet> fakeCamera(std::vector<std::string> &log)
  {
    auto attrs = std::make_shared<AttributeSet>();
    auto autofocus = std::make_shared<bool>(true);
    attrs->add("focus_automatic_continuous", {{"type", "boolean"}, {"default", true}, {"x-order", -1}}, [autofocus] { return json(*autofocus); },
               [autofocus, &log](const json &v) {
                 log.push_back("autofocus");
                 *autofocus = v.get<bool>();
                 return v;
               });
    attrs->add(
      "focus_absolute", {{"type", "integer"}, {"minimum", 0}, {"maximum", 255}, {"x-step", 5}, {"default", 0}}, {},
      [&log](const json &v) {
        log.push_back("focus");
        return json(v.get<int>() / 5 * 5);// The device rounds to its step.
      },
      [autofocus] { return json {{"active", !*autofocus}}; });
    attrs->add("auto_exposure", {{"type", "integer"}, {"default", 3}, {"x-order", -1}, {"oneOf", json::array({{{"const", 1}, {"title", "Manual Mode"}}, {{"const", 3}, {"title", "Aperture Priority Mode"}}})}});
    attrs->add("serial", {{"type", "string"}, {"readOnly", true}}, [] { return json("7FA2D1D5"); });
    return attrs;
  }
}// namespace

TEST_CASE("Attribute values are checked against their schema")
{
  using Ravl2::validateAttributeValue;
  const json range = {{"type", "integer"}, {"minimum", 3}, {"maximum", 2047}};
  CHECK_FALSE(validateAttributeValue(range, 300));
  CHECK_FALSE(validateAttributeValue(range, 300.0));// A whole float is an integer
  CHECK(validateAttributeValue(range, 300000).value() == "300000 is above the maximum 2047");
  CHECK(validateAttributeValue(range, 2));
  CHECK(validateAttributeValue(range, 3.5));
  CHECK(validateAttributeValue(range, "300"));
  CHECK(validateAttributeValue({{"type", "boolean"}}, 1));
  const json menu = {{"type", "integer"}, {"oneOf", json::array({{{"const", 1}, {"title", "Manual Mode"}}, {{"const", 3}, {"title", "Aperture Priority Mode"}}})}};
  CHECK_FALSE(validateAttributeValue(menu, 3));
  CHECK(validateAttributeValue(menu, 0).value().find("1 (Manual Mode)") != std::string::npos);
  CHECK(validateAttributeValue({{"enum", {"a", "b"}}}, "c"));
}

TEST_CASE("Attribute text converts by the schema")
{
  using Ravl2::parseAttributeValue;
  CHECK(parseAttributeValue("x", {{"type", "boolean"}}, "off") == json(false));
  CHECK(parseAttributeValue("x", {{"type", "boolean"}}, "1") == json(true));
  CHECK(parseAttributeValue("x", {{"type", "integer"}}, "-36000") == json(-36000));
  CHECK(parseAttributeValue("x", {{"type", "number"}}, "2.5") == json(2.5));
  CHECK(parseAttributeValue("x", {{"type", "string"}}, "abc") == json("abc"));
  const json menu = {{"type", "integer"}, {"oneOf", json::array({{{"const", 1}, {"title", "Manual Mode"}}, {{"const", 3}, {"title", "Aperture Priority Mode"}}})}};
  CHECK(parseAttributeValue("auto_exposure", menu, "1") == json(1));
  CHECK(parseAttributeValue("auto_exposure", menu, "Manual Mode") == json(1));
  CHECK(parseAttributeValue("auto_exposure", menu, "manual") == json(1));
  CHECK(parseAttributeValue("auto_exposure", menu, "aperture_priority") == json(3));
  CHECK_THROWS_AS(parseAttributeValue("auto_exposure", menu, "0"), AttributeError);
  CHECK_THROWS_AS(parseAttributeValue("x", {{"type", "integer"}}, "12abc"), AttributeError);
  CHECK_THROWS_AS(parseAttributeValue("x", {{"type", "integer"}, {"maximum", 10}}, "11"), AttributeError);
  CHECK(Ravl2::toAttributeName("Focus, Automatic Continuous") == "focus_automatic_continuous");
  CHECK(Ravl2::toAttributeName("Exposure Time, Absolute") == "exposure_time_absolute");
  CHECK(Ravl2::toAttributeName("  White Balance Temperature ") == "white_balance_temperature");
}

TEST_CASE("AttributeSet gets, sets and refuses clearly")
{
  std::vector<std::string> log;
  auto attrs = fakeCamera(log);

  CHECK(attrs->get("serial") == "7FA2D1D5");
  CHECK(attrs->get("auto_exposure") == 3);// The default until set
  CHECK(attrs->has("focus_absolute"));
  CHECK_FALSE(attrs->has("zoom"));
  CHECK(attrs->schemaOf("focus_absolute")["maximum"] == 255);

  auto reasonOf = [&](auto &&call) {
    try {
      call();
    } catch(const AttributeError &e) {
      return e.reason();
    }
    FAIL("No AttributeError");
    return AttributeError::Reason::Unknown;
  };
  CHECK(reasonOf([&] { (void)attrs->get("zoom"); }) == AttributeError::Reason::Unknown);
  CHECK(reasonOf([&] { attrs->set("serial", "x"); }) == AttributeError::Reason::ReadOnly);
  CHECK(reasonOf([&] { attrs->set("focus_absolute", 300); }) == AttributeError::Reason::Invalid);
  CHECK(reasonOf([&] { attrs->set("focus_absolute", 30); }) == AttributeError::Reason::Inactive);
  try {
    (void)attrs->get("zoom");
  } catch(const AttributeError &e) {
    CHECK(std::string(e.what()).find("focus_absolute") != std::string::npos);// Lists what there is
  }

  attrs->set("focus_automatic_continuous", false);
  CHECK(attrs->set("focus_absolute", 38) == 35);// The value in effect, after the device rounded it
  CHECK(attrs->get("focus_absolute") == 35);
  CHECK(attrs->state("focus_absolute")["active"] == true);
}

TEST_CASE("Attributes apply modes before the values they override")
{
  std::vector<std::string> log;
  auto attrs = fakeCamera(log);

  // Given value first, mode second: apply() still turns autofocus off first.
  const json effective = attrs->apply(json::parse(R"({"focus_absolute": 40, "focus_automatic_continuous": false, "auto_exposure": 1})"));
  CHECK(log == std::vector<std::string> {"autofocus", "focus"});
  CHECK(effective == json::parse(R"({"focus_absolute": 40, "focus_automatic_continuous": false, "auto_exposure": 1})"));

  // Everything is checked before anything is set.
  log.clear();
  CHECK_THROWS_AS(attrs->apply(json::parse(R"({"focus_automatic_continuous": true, "focus_absolute": 999})")), AttributeError);
  CHECK(log.empty());

  // values() records the settings; applying them again restores them.
  const json saved = attrs->values();
  CHECK(saved["serial"] == "7FA2D1D5");
  CHECK(saved["focus_absolute"] == 40);

  // reset(): values before modes, so focus returns to its default before autofocus goes back on.
  log.clear();
  attrs->reset();
  CHECK(log == std::vector<std::string> {"focus", "autofocus"});
  CHECK(attrs->get("focus_automatic_continuous") == true);
  CHECK(attrs->get("auto_exposure") == 3);

  // Text, as from a URL query.
  Ravl2::applyAttributeText(*attrs, {{"focus_absolute", "20"}, {"focus_automatic_continuous", "0"}, {"auto_exposure", "manual"}});
  CHECK(attrs->get("focus_absolute") == 20);
  CHECK(attrs->get("auto_exposure") == 1);
  CHECK_THROWS_AS(Ravl2::applyAttributeText(*attrs, {{"focus", "20"}}), AttributeError);

  const std::string listing = Ravl2::describeAttributes(*attrs);
  CHECK(listing.find("focus_absolute") != std::string::npos);
  CHECK(listing.find("0..255 step 5") != std::string::npos);
  CHECK(listing.find("1 (Manual Mode), 3 (Aperture Priority Mode)") != std::string::npos);
  CHECK(listing.find("read-only") != std::string::npos);
}

TEST_CASE("Attribute components, watching and chaining")
{
  std::vector<std::string> log;
  auto color = fakeCamera(log);
  auto device = std::make_shared<AttributeSet>();
  device->add("name", {{"type", "string"}, {"readOnly", true}, {"default", "D455"}});
  device->addComponent("color", color);
  device->add("depth.laser_power", {{"type", "number"}, {"minimum", 0}, {"maximum", 360}, {"default", 150}, {"x-unit", "mW"}});

  const json schema = device->schema();
  CHECK(schema["properties"]["color"]["properties"]["focus_absolute"]["maximum"] == 255);
  CHECK(schema["properties"]["depth"]["properties"]["laser_power"]["x-unit"] == "mW");

  std::vector<std::string> changes;
  Ravl2::CallbackSet watches;
  watches += device->onChange("color", [&](std::string_view name, const json &) { changes.emplace_back(name); });
  device->set("color.focus_automatic_continuous", false);
  device->set("depth.laser_power", 100);
  CHECK(changes == std::vector<std::string> {"color.focus_automatic_continuous"});
  CHECK(device->get("depth.laser_power") == 100);

  const json v = device->values();
  CHECK(v["color"]["focus_automatic_continuous"] == false);
  CHECK(v["depth"]["laser_power"] == 100);
  device->apply(json::parse(R"({"color": {"focus_absolute": 25}})"));
  CHECK(color->get("focus_absolute") == 25);

  // A wrapper's own attributes first, then those of what it wraps.
  auto own = std::make_shared<AttributeSet>();
  own->add("name", {{"type", "string"}, {"readOnly", true}, {"default", "wrapper"}});
  auto chained = Ravl2::chainAttributes(own, device);
  CHECK(chained->get("name") == "wrapper");
  CHECK(chained->get("depth.laser_power") == 100);
  int seen = 0;
  auto handle = chained->onChange("", [&](std::string_view, const json &) { ++seen; });
  device->set("depth.laser_power", 120);
  CHECK(seen == 1);
  handle.remove();
  CHECK(Ravl2::chainAttributes(nullptr, device) == device);
}

TEST_CASE("Streams carry attributes through their wrappers")
{
  auto attrs = std::make_shared<AttributeSet>();
  attrs->add("title", {{"type", "string"}, {"default", "clip"}});
  auto stream = std::make_shared<Ravl2::StreamInputCall<int>>([](std::streampos &) -> std::optional<int> { return 1; });
  CHECK(stream->attributes() == nullptr);
  stream->setAttributes(attrs);
  Ravl2::StreamInputProxy<int> proxy(stream);
  REQUIRE(proxy.attributes());
  CHECK(proxy.attributes()->get("title") == "clip");
}
