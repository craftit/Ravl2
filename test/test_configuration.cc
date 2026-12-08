//
// Created by Charles Galambos on 22/07/2021.
//

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Configuration.hh"
#include "Ravl2/Logging.hh"

class TestClass
{
public:
  explicit TestClass(Ravl2::Configuration &config)
  {
    m_a = config.getNumber("value", "test 1", 0, 0, 100);
  }

  int m_a = 0;
};

[[maybe_unused]] static bool g_register1 = Ravl2::defaultConfigFactory().registerDirectType<TestClass>("TestClass");

TEST_CASE("Configuration")
{
  SECTION("Values")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( { "a":1,"b":2 } )");

    ASSERT_EQ(config.getNumber("a", "test 1", 0, 0, 100), 1);
    ASSERT_EQ(config.getNumber("b", "test 2", 0, 0, 100), 2);
  }
  
  SECTION("Bool")
  {
    // Regression: get<bool> routed through the generic init<bool>, which read the
    // JSON value as a string ("true"/"false") and parsed it with `istringstream >>
    // bool` WITHOUT std::boolalpha — so a JSON `true`/`false` silently yielded the
    // default. (getBool worked; get<bool> did not.) Fixed by a fromString<bool>
    // specialisation. Both accessors must now read JSON booleans, overriding the
    // default in both directions.
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( { "t":true, "f":false } )");
    ASSERT_EQ(config.get<bool>("t", "true field, default false", false), true);
    ASSERT_EQ(config.get<bool>("f", "false field, default true", true), false);
    ASSERT_EQ(config.getBool("t", "true field, default false", false), true);
    ASSERT_EQ(config.getBool("f", "false field, default true", true), false);
    // Absent key falls back to the supplied default (both signs).
    ASSERT_EQ(config.get<bool>("missing", "absent, default true", true), true);
    ASSERT_EQ(config.get<bool>("missing2", "absent, default false", false), false);
  }

  SECTION("Vector")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( { "a":[1,2,3],"b":[4,5,6] } )");
    
    auto a = config.getNumericVector<float>("a", "test 1", 0.0f, 0.0f, 100.0f,3);
    auto b = config.getNumericVector<float>("b", "test 2", 0.0f, 0.0f, 100.0f,3);
    ASSERT_EQ(a.size(), 3);
    ASSERT_EQ(b.size(), 3);
    ASSERT_EQ(a[0], 1);
    ASSERT_EQ(a[1], 2);
    ASSERT_EQ(a[2], 3);
    ASSERT_EQ(b[0], 4);
    ASSERT_EQ(b[1], 5);
    ASSERT_EQ(b[2], 6);
    
    // Any number of elements; none if it isn't given.
    constexpr size_t anySize = std::numeric_limits<size_t>::max();
    Ravl2::Configuration lists = Ravl2::Configuration::fromJSONString(R"( { "f":[1,2.5], "i":[7] } )");
    CHECK(lists.getNumericVector<float>("f", "floats", 0.0f, 0.0f, 100.0f, anySize) == std::vector<float> {1.0f, 2.5f});
    CHECK(lists.getNumericVector<int>("i", "ints", 0, 0, 100, anySize) == std::vector<int> {7});
    CHECK(lists.getNumericVector<float>("f2", "not given", 1.0f, 0.0f, 100.0f, anySize).empty());

    // Get as a point
    auto pnt = config.getPoint<float,3>("a", "test 1", 0.0f, 0.0f, 100.0f);
    ASSERT_EQ(pnt[0], 1);
    ASSERT_EQ(pnt[1], 2);
    ASSERT_EQ(pnt[2], 3);
  }
  
  SECTION("StringVector")
  {
    // Regression: Configuration::getVector<std::string> used to route through
    // initObjectArray -> getChildNodes -> iter::key(), which throws
    // invalid_iterator.207 on array iterators. The primitive-aware path goes
    // through initStringVector, which iterates the JSON array directly.
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
      "topics": ["action", "actuator"],
      "empty": []
    } )");

    auto topics = config.getVector<std::string>("topics", "topic names", {});
    ASSERT_EQ(topics.size(), 2);
    ASSERT_EQ(topics[0], "action");
    ASSERT_EQ(topics[1], "actuator");

    auto empty = config.getVector<std::string>("empty", "empty list", {});
    ASSERT_EQ(empty.size(), 0);

    // Absent field also returns an empty vector via the base default.
    auto absent = config.getVector<std::string>("not_there", "absent", {});
    ASSERT_EQ(absent.size(), 0);
  }

  SECTION("getChildNodes refuses arrays loudly")
  {
    // getChildNodes() must not be called on arrays — nlohmann's iter::key()
    // throws invalid_iterator.207. We catch that case at our boundary and
    // throw a runtime_error with the offending path + JSON type so callers
    // get a useful diagnostic instead of a cryptic library trap.
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
      "items": [1, 2, 3]
    } )");
    // getVector<int> still goes through initObjectArray -> getChildNodes
    // (no primitive-aware shortcut for ints yet); the new branch in
    // getChildNodes turns the underlying iter::key() failure into a clear
    // std::runtime_error with the offending path.
    REQUIRE_THROWS_AS(config.getVector<int>("items", "int array", "default"),
                      std::runtime_error);
  }

  SECTION("Matrix")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( { "a":[1,2,3,4,5,6,7,8,9] } )");
    
    auto mat =  config.getMatrix<float,3,3>("a", "test 1", 0.0f, 0.0f, 100.0f);
    EXPECT_FLOAT_EQ(mat(0,0),1);
    EXPECT_FLOAT_EQ(mat(0,1),2);
    EXPECT_FLOAT_EQ(mat(0,2),3);
    EXPECT_FLOAT_EQ(mat(1,0),4);
    EXPECT_FLOAT_EQ(mat(1,1),5);
    EXPECT_FLOAT_EQ(mat(1,2),6);
    EXPECT_FLOAT_EQ(mat(2,0),7);
    EXPECT_FLOAT_EQ(mat(2,1),8);
    EXPECT_FLOAT_EQ(mat(2,2),9);
  }
  
  
  SECTION("UseGroup")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
	 "group": {
		"a": { "value":1 },
	  "b": { "value":2 }
	 }
} )");

    std::vector<TestClass> values;
    config.useGroup("group", "test 1", values);
    ASSERT_EQ(values.size(), 2);
    ASSERT_EQ(values[0].m_a, 1);
    ASSERT_EQ(values[1].m_a, 2);
  }

  SECTION("AnonChild")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
           "group": {
                  "a": { "value":1 },
            "b": { "value":2 }
           }
  } )");
    auto groupConfig = config.child("group", "hello");
    std::shared_ptr<TestClass> testVal1;
    std::shared_ptr<TestClass> testVal2;
    groupConfig.useComponent("a", "test 1", testVal1);
    groupConfig.useComponent("b", "test 1", testVal2);
    EXPECT_EQ(testVal1->m_a, 1);
    EXPECT_EQ(testVal2->m_a, 2);
  }

  SECTION("UnusedField")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
                  "a": { "value":1, "extra":2 }
  } )");

    std::shared_ptr<TestClass> testVal1;
    CHECK_THROWS(config.useComponent("a", "test 1", testVal1));
  }

  SECTION("Duration")
  {
    // Test with numeric values (integer and floating point)
    Ravl2::Configuration config1 = Ravl2::Configuration::fromJSONString(R"( {
      "intSeconds": 42,
      "floatSeconds": 10.5
    } )");

    // Integer seconds
    auto seconds = config1.getDuration<int64_t>("intSeconds", "Integer seconds", std::chrono::seconds(0));
    ASSERT_EQ(seconds.count(), 42);

    // Floating point seconds
    auto floatSeconds = config1.getDuration<double>("floatSeconds", "Float seconds", std::chrono::duration<double>(0));
    ASSERT_EQ(floatSeconds.count(), 10.5);

    // Test with string values and different units
    Ravl2::Configuration config2 = Ravl2::Configuration::fromJSONString(R"( {
      "seconds": "30s",
      "milliseconds": "500ms",
      "microseconds": "750us",
      "minutes": "5min",
      "hours": "2h",
      "floatHours": "1.5h",
      "plainNumber": "42"
    } )");

    // String with seconds unit
    auto stringSeconds = config2.getDuration<int64_t>("seconds", "String seconds", std::chrono::seconds(0));
    ASSERT_EQ(stringSeconds.count(), 30);

    // String with milliseconds unit
    auto ms = config2.getDuration<int64_t, std::milli>("milliseconds", "Milliseconds", std::chrono::milliseconds(0));
    ASSERT_EQ(ms.count(), 500);

    // String with microseconds unit
    auto us = config2.getDuration<int64_t, std::micro>("microseconds", "Microseconds", std::chrono::microseconds(0));
    ASSERT_EQ(us.count(), 750);

    // String with minutes unit
    auto minutes = config2.getDuration<int64_t, std::ratio<60>>("minutes", "Minutes", std::chrono::minutes(0));
    ASSERT_EQ(minutes.count(), 5);

    // String with hours unit
    auto hours = config2.getDuration<int64_t, std::ratio<3600>>("hours", "Hours", std::chrono::hours(0));
    ASSERT_EQ(hours.count(), 2);

    // String with floating point hours
    auto floatHours = config2.getDuration<double, std::ratio<3600>>("floatHours", "Float hours", std::chrono::duration<double, std::ratio<3600>>(0));
    ASSERT_EQ(floatHours.count(), 1.5);

    // String with a plain number (should be interpreted as seconds)
    auto plainNumber = config2.getDuration<int64_t>("plainNumber", "Plain number", std::chrono::seconds(0));
    ASSERT_EQ(plainNumber.count(), 42);

    // Test unit conversion (get seconds as milliseconds)
    auto secondsAsMs = config2.getDuration<int64_t, std::milli>("seconds", "Seconds as milliseconds", std::chrono::milliseconds(0));
    ASSERT_EQ(secondsAsMs.count(), 30000); // 30s = 30000ms

    // Test floating point with integer duration
    auto floatAsInt = config2.getDuration<int64_t>("floatHours", "Float hours as int", std::chrono::seconds(0));
    ASSERT_EQ(floatAsInt.count(), 5400); // 1.5h = 5400s
  }

  SECTION("DurationDefaults")
  {
    //Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::initializeLogging();
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {} )");

    // Test with a default value
    SPDLOG_INFO("Checking default value");
    auto defaultValue = config.getDuration<int64_t>("nonexistent", "Uses default", std::chrono::seconds(60));
    SPDLOG_INFO("Default value: {}", defaultValue.count());
    ASSERT_EQ(defaultValue.count(), 60);

    // Check we throw if we give an invalid default value.
    CHECK_THROWS(config.getDuration<int64_t>("seconds", "With minimum", std::chrono::seconds(30), std::chrono::seconds(60)));
  }

  SECTION("DurationErrors")
  {
    Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
    Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {
      "invalid": "not a duration",
      "outOfRange": "1000s"
    } )");

    // Test with invalid string format
    CHECK_THROWS(config.getDuration<int64_t>("invalid", "Invalid format", std::chrono::seconds(0)));

    // Test with value out of range
    CHECK_THROWS(config.getDuration<int64_t>("outOfRange", "Out of range", std::chrono::seconds(0), std::chrono::seconds(0), std::chrono::seconds(500)));
  }
}

namespace
{
  struct CfgTestBase {
    virtual ~CfgTestBase() = default;
  };
  struct CfgTestA : CfgTestBase {
    explicit CfgTestA(Ravl2::Configuration &) {}
  };
}// namespace

TEST_CASE("ConfigFactory registration and default lookup")
{
  Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
  auto factory = std::make_shared<Ravl2::ConfigFactory>();
  CHECK(factory->registerNamedType<CfgTestBase, CfgTestA>("A"));
  // A duplicate used to throw out of a noexcept function (std::terminate); it now reports failure.
  CHECK_FALSE(factory->registerNamedType<CfgTestBase, CfgTestA>("A"));

  // No default was registered: asking for one is a clear error, not std::bad_function_call from an empty entry.
  Ravl2::Configuration config = Ravl2::Configuration::fromJSONString(R"( {} )");
  CHECK_THROWS_AS(factory->create(typeid(std::shared_ptr<CfgTestBase>), "default", config), std::runtime_error);
}

TEST_CASE("ConfigNode setValue fixes the type of an empty node")
{
  Ravl2::ConfigNode node;
  REQUIRE(node.setValue(std::any(42)));
  // The recorded type used to be the old empty value's (void).
  CHECK(node.fieldType() == typeid(int));
}

