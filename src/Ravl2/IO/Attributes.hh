//! @file
//! @brief Named, typed, live attributes of a stream, device or component, described by JSON Schema.
//! @details
//! See the "Attributes" section of IO/ReadMe.md for the design, and how it relates to Configuration.
//!
//! The Ravl2 counterpart of RAVL's AttributeCtrlC. Anything that has settings or metadata worth reaching at run
//! time (a camera's focus and exposure, a file's title and frame rate, an encoder's options, an algorithm's live
//! parameters) offers them through an Attributes handle, got from a method such as
//! StreamInputBase::attributes(), rather than by inheriting an interface.
//!
//! Values are nlohmann::json throughout, and each attribute is described by a JSON Schema fragment, so settings
//! can be stored, applied, validated and shown (e.g. by a generic Display panel) without knowing where they
//! came from.

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "Ravl2/CallbackArray.hh"

namespace Ravl2
{
  //! @brief An attribute couldn't be read or set.
  //! The message names the attribute, the value and, where it helps, what would have been accepted (the range,
  //! the enum values, or the attributes that exist).
  class AttributeError : public std::invalid_argument
  {
  public:
    enum class Reason
    {
      Unknown,  //!< No attribute of that name
      ReadOnly, //!< The attribute can't be set (schema "readOnly": true)
      Invalid,  //!< The value doesn't satisfy the attribute's schema (type, range, enum, ...)
      Inactive, //!< Can't be set now, e.g. focus while autofocus is on (see Attributes::state())
      Refused   //!< The device, file or component refused a value the schema allows
    };

    AttributeError(Reason reason, std::string name, const std::string &message)
        : std::invalid_argument(message),
          mReason(reason),
          mName(std::move(name))
    {}

    [[nodiscard]] Reason reason() const noexcept { return mReason; }

    //! The attribute's full (dotted) name.
    [[nodiscard]] const std::string &name() const noexcept { return mName; }

  private:
    Reason mReason;
    std::string mName;
  };

  //! @brief Handle to the attributes of a stream, device or component.
  //!
  //! @par Names
  //! Attribute names are lower case snake_case (V4L2's own control names are used as they are, e.g.
  //! "focus_absolute"). A component's attributes are reached with a dotted name, "color.exposure", and appear in
  //! the schema and in values() as a nested object: {"color": {"exposure": 10000}}.
  //!
  //! @par Schema
  //! schema() returns {"type": "object", "properties": {name: fragment, ...}}. The fragments use this subset of
  //! JSON Schema (2020-12), which validateAttributeValue() checks:
  //!  - "type": "boolean", "integer", "number", "string", or "object" (a component); "array" of those;
  //!  - "title", "description", "default";
  //!  - "minimum", "maximum";
  //!  - "enum", or "oneOf": [{"const": value, "title": label}, ...] for a menu with labels;
  //!  - "readOnly": true for something that can be read but not set (a serial number, a file's duration).
  //! and these RAVL2 keywords:
  //!  - "x-unit": the unit of a number, e.g. "us", "100us", "K", "Hz", "s";
  //!  - "x-step": the step between values, counted from "minimum" (as V4L2 defines it; JSON Schema's
  //!    "multipleOf" counts from 0). Not checked: a value between steps is rounded by the owner, not refused;
  //!  - "x-order": the order apply() sets attributes in, lower first (default 0). Modes come before the values
  //!    they enable: autofocus (-1) before focus (0), so setting both in one apply() works on cameras that refuse a
  //!    value while its auto mode is on;
  //!  - "x-volatile": true if the value can change without being set (gain under auto gain), so it mustn't be
  //!    cached.
  //! The schema may change while the handle is open (an exposure range that depends on the frame rate), so ask
  //! for it again rather than keeping a copy.
  //!
  //! @par Errors
  //! Methods throw AttributeError, never return a silent false. A value the driver merely rounds (to a step, or
  //! clamped by firmware) isn't an error: set() returns what is in effect.
  //!
  //! @par Thread safety
  //! Every method is thread-safe, and may be called while the stream it belongs to is being read or written
  //! from another thread (a UI changing exposure during a recording). apply(), reset(), values() and settings() make
  //! several accesses, so another thread's changes can come between them.
  class Attributes
  {
  public:
    Attributes() = default;
    Attributes(const Attributes &) = delete;
    Attributes &operator=(const Attributes &) = delete;
    virtual ~Attributes() = default;

    //! The JSON Schema of every attribute, as described above.
    [[nodiscard]] virtual nlohmann::json schema() const = 0;

    //! The schema fragment of one attribute (or component). @throws AttributeError (Unknown)
    [[nodiscard]] nlohmann::json schemaOf(std::string_view name) const;

    //! True if 'name' is an attribute.
    [[nodiscard]] virtual bool has(std::string_view name) const;

    //! The current value of an attribute. @throws AttributeError (Unknown)
    [[nodiscard]] virtual nlohmann::json get(std::string_view name) const = 0;

    //! Every attribute's value as one object (nested for components): the record of what was in effect, e.g.
    //! for a recording's sidecar. Write-only attributes are left out.
    [[nodiscard]] nlohmann::json values() const;

    //! The writable, active attributes' values: what to store to repeat the settings later with apply().
    //! values() also has read-only ones (a serial number) and inactive ones (a focus value while autofocus is
    //! on), which apply() refuses.
    [[nodiscard]] nlohmann::json settings() const;

    //! @brief Set an attribute.
    //! The value is checked against the schema first, then given to the owner.
    //! @return The value in effect afterwards, read back after the driver adjusted it.
    //! @throws AttributeError (Unknown, ReadOnly, Invalid, Inactive or Refused)
    virtual nlohmann::json set(std::string_view name, const nlohmann::json &value) = 0;

    //! @brief Set several attributes, from an object like values() returns.
    //! Every value is checked against the schema before any is set; then they're set in "x-order" order. If the
    //! owner refuses one part way through, those before it stay set (values() says what is in effect) and the
    //! error names the one refused.
    //! @return The values in effect afterwards, for the attributes given.
    virtual nlohmann::json apply(const nlohmann::json &values);

    //! @brief Set every writable attribute that has a schema "default" back to it.
    //! Values are set before the modes that override them (highest "x-order" first), so a camera's focus goes
    //! back to its default before autofocus is turned back on; an attribute inactive at its turn is left alone.
    //! @return The values in effect afterwards.
    virtual nlohmann::json reset();

    //! @brief The dynamic state of an attribute, for a UI or a check before set():
    //! {"active": bool} (false while an auto mode overrides it), "reason" (why it's inactive, e.g.
    //! "enable_auto_exposure is on") if the owner says, and anything else it reports.
    //! The default is {"active": true}. @throws AttributeError (Unknown)
    [[nodiscard]] virtual nlohmann::json state(std::string_view name) const;

    //! Callback for a changed value: the attribute's full name and its new value.
    using ChangeCallbackT = std::function<void(std::string_view name, const nlohmann::json &value)>;

    //! @brief Be told when attributes change: always for changes through this handle, and for changes the owner
    //! notices itself (a device event, a value it polls). "x-volatile" values aren't polled for this; read them.
    //! @param name The attribute to watch, a component (its prefix) to watch all of it, or "" for everything.
    //! @return A handle; remove it, or keep it in a CallbackSet, to stop. Remove it before the Attributes go.
    virtual CallbackHandle onChange(std::string_view name, ChangeCallbackT callback);

  protected:
    //! Call the onChange() callbacks for 'name'. For implementations.
    void notifyChange(std::string_view name, const nlohmann::json &value);

  private:
    CallbackArray<ChangeCallbackT> mCallbacks;
  };

  //! @brief An in-memory Attributes: a building block for implementations, and a standalone set of settings
  //! (RAVL's AttributeSet).
  //! Each attribute has a schema fragment and optionally a getter and a setter. Without a getter, the last
  //! value set (or the default) is returned; without a setter, a valid value is simply stored.
  //! @code
  //! auto attrs = std::make_shared<AttributeSet>();
  //! attrs->add("focus_absolute", {{"type", "integer"}, {"minimum", 0}, {"maximum", 255}, {"default", 0}},
  //!            [dev] { return dev->getControl(V4L2_CID_FOCUS_ABSOLUTE); },
  //!            [dev](const nlohmann::json &v) { return dev->setControl(V4L2_CID_FOCUS_ABSOLUTE, v.get<int>()); });
  //! @endcode
  class AttributeSet : public Attributes
  {
  public:
    using GetterT = std::function<nlohmann::json()>;
    //! Takes a value that satisfies the schema; returns the value in effect (throw AttributeError to refuse).
    using SetterT = std::function<nlohmann::json(const nlohmann::json &)>;
    //! Returns the attribute's state(), e.g. {"active": false} while an automatic mode overrides it; set()
    //! refuses an inactive attribute.
    using StateT = std::function<nlohmann::json()>;

    AttributeSet();
    ~AttributeSet() override;

    //! Add an attribute (a dotted name adds it to a component). Replaces one of the same name.
    void add(std::string name, nlohmann::json schema, GetterT getter = {}, SetterT setter = {}, StateT state = {});

    //! Add a component's attributes under 'prefix': "color" makes "color.exposure" from the other's "exposure".
    void addComponent(std::string prefix, std::shared_ptr<Attributes> component);

    //! Remove an attribute or a component.
    void remove(std::string_view name);

    //! Tell watchers that a value changed by itself (a device event). For implementations.
    void changed(std::string_view name, const nlohmann::json &value) { notifyChange(name, value); }

    [[nodiscard]] nlohmann::json schema() const override;
    [[nodiscard]] nlohmann::json get(std::string_view name) const override;
    nlohmann::json set(std::string_view name, const nlohmann::json &value) override;
    [[nodiscard]] nlohmann::json state(std::string_view name) const override;

  private:
    struct Impl;
    std::shared_ptr<Impl> mImpl;
  };

  //! @brief The attributes of 'own' and, for names it doesn't have, of 'parent'.
  //! For wrappers (a type conversion, a latest-frame reader, a proxy) so that a request made on the outer stream
  //! reaches whichever stream underneath owns the attribute, as RAVL's ParentCtrl did. Either may be null; if
  //! one is, the other is returned as it is. Watching the chain watches both.
  [[nodiscard]] std::shared_ptr<Attributes> chainAttributes(std::shared_ptr<Attributes> own, std::shared_ptr<Attributes> parent);

  //! @brief Check a value against an attribute's schema fragment (the subset described at Attributes): type,
  //! minimum and maximum, enum, const and oneOf ("x-step" isn't checked).
  //! @return std::nullopt if it's valid, otherwise why not, e.g. "300000 is above the maximum 2047".
  [[nodiscard]] std::optional<std::string> validateAttributeValue(const nlohmann::json &schema, const nlohmann::json &value);

  //! @brief Convert text (a URL query value, a command-line argument) to the value a schema fragment expects:
  //! "1"/"0"/"true"/"false"/"on"/"off"/"yes"/"no" for a boolean, a number for "integer" or "number", otherwise the
  //! string. A menu (enum or oneOf) also takes a choice by its title, compared as toAttributeName() makes it, or by
  //! the unique start of one: "manual" for V4L2's "Manual Mode".
  //! @throws AttributeError (Invalid) naming 'name' if the text doesn't convert or isn't valid for the schema.
  [[nodiscard]] nlohmann::json parseAttributeValue(std::string_view name, const nlohmann::json &schema, std::string_view text);

  //! @brief Set attributes from text pairs, such as a URL's query: each value is converted by its schema with
  //! parseAttributeValue(), then all are set with apply().
  //! @return The values in effect afterwards.
  nlohmann::json applyAttributeText(Attributes &attributes, const std::vector<std::pair<std::string, std::string>> &settings);

  //! @brief An attribute name from a label, as v4l2-ctl makes its control names: lower case letters and digits,
  //! with one '_' for each run of anything else between them. "Focus, Automatic Continuous" ->
  //! "focus_automatic_continuous".
  [[nodiscard]] std::string toAttributeName(std::string_view label);

  //! @brief A readable listing, one attribute per line with its type, range or choices, unit, current value and
  //! whether it's read-only or inactive:
  //! "focus_absolute  integer 0..255 step 1  = 38  (default 0)".
  [[nodiscard]] std::string describeAttributes(const Attributes &attributes);

}// namespace Ravl2
