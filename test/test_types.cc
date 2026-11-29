//
// Created by charles galambos on 21/09/2025.
//

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/Concepts.hh"

namespace Ravl2
{
  namespace
  {
    struct Base
    {
      virtual ~Base() = default;
      int i = 0;
    };

    struct Derived
      : public Base
    {
      int j = 0;
    };

  }

  TEST_CASE("typename")
  {
    std::string str;
    CHECK(typeName<std::string>() == "std::string");
    CHECK(typeName(str) == "std::string");
    CHECK(typeName(typeid(str)) == "std::string");
    registerTypeName(typeid(Base),"Test::Base");
    registerTypeName(typeid(Derived),"Test::Derived");
    Derived obj;
    Base objBase;
    Base *objPtr = &obj;
    CHECK(typeName(*objPtr) == "Test::Derived");
    CHECK(typeName<Base>() == "Test::Base");
    CHECK(typeName(obj) == "Test::Derived");
    CHECK(typeName(objBase) == "Test::Base");
    objPtr = &objBase;
    CHECK(typeName(*objPtr) == "Test::Base");
  }

  TEST_CASE("fromString<bool> accepts words in any case")
  {
    CHECK(fromString<bool>("True"));
    CHECK(fromString<bool>("TRUE"));
    CHECK(fromString<bool>("1"));
    CHECK_FALSE(fromString<bool>("False"));
    CHECK_FALSE(fromString<bool>("0"));
  }

  // IndexType accepts integers only.
  static_assert(IndexType<int>);
  static_assert(IndexType<const unsigned &>);
  static_assert(IndexType<std::size_t>);
  static_assert(!IndexType<float>);
  static_assert(!IndexType<std::string>);

}
