//! @file
//! @brief Attributes: base behaviour, AttributeSet, chaining, validation and text conversion.

#include "Ravl2/IO/Attributes.hh"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <mutex>
#include <utility>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace Ravl2
{
  namespace
  {
    using json = nlohmann::json;

    //! "color.exposure" -> "/color/exposure"
    json::json_pointer pointerFor(std::string_view name)
    {
      std::string path = "/";
      for(char c : name)
        path += c == '.' ? '/' : c;
      return json::json_pointer(path);
    }

    //! Where 'name' sits in an object schema: "color.exposure" -> "/properties/color/properties/exposure".
    json::json_pointer schemaPointerFor(std::string_view name)
    {
      std::string path = "/properties/";
      for(char c : name) {
        if(c == '.')
          path += "/properties/";
        else
          path += c;
      }
      return json::json_pointer(path);
    }

    //! A component: an object with properties of its own.
    bool isComponent(const json &fragment)
    {
      return fragment.is_object() && fragment.contains("properties") && fragment.value("type", "") == "object";
    }

    //! The full names of every attribute (not component) under 'objectSchema'.
    void leafNames(const json &objectSchema, const std::string &prefix, std::vector<std::string> &names)
    {
      auto props = objectSchema.find("properties");
      if(props == objectSchema.end() || !props->is_object())
        return;
      for(auto it = props->begin(); it != props->end(); ++it) {
        const std::string full = prefix.empty() ? it.key() : prefix + "." + it.key();
        if(isComponent(it.value()))
          leafNames(it.value(), full, names);
        else
          names.push_back(full);
      }
    }

    std::vector<std::string> leafNames(const json &objectSchema)
    {
      std::vector<std::string> names;
      leafNames(objectSchema, "", names);
      return names;
    }

    std::string joinNames(const std::vector<std::string> &names)
    {
      std::string text;
      for(const auto &n : names) {
        if(!text.empty())
          text += ", ";
        text += n;
      }
      return text;
    }

    //! The fragment for 'name' in an object schema, or null.
    const json *findFragment(const json &objectSchema, std::string_view name)
    {
      const json *at = &objectSchema;
      while(true) {
        const auto dot = name.find('.');
        const std::string part(name.substr(0, dot));
        auto props = at->find("properties");
        if(props == at->end() || !props->is_object())
          return nullptr;
        auto it = props->find(part);
        if(it == props->end())
          return nullptr;
        if(dot == std::string_view::npos)
          return &*it;
        at = &*it;
        name = name.substr(dot + 1);
      }
    }

    [[noreturn]] void throwUnknown(std::string_view name, const json &objectSchema)
    {
      throw AttributeError(AttributeError::Reason::Unknown, std::string(name),
                           fmt::format("No attribute '{}'. Attributes: {}", name, joinNames(leafNames(objectSchema))));
    }

    int orderOf(const json &fragment)
    {
      return fragment.value("x-order", 0);
    }

    bool isReadOnly(const json &fragment)
    {
      return fragment.value("readOnly", false);
    }

    bool isWriteOnly(const json &fragment)
    {
      return fragment.value("writeOnly", false);
    }

    //! Flatten {"a": 1, "color": {"exposure": 2}} into ("a", 1), ("color.exposure", 2), descending only where the
    //! schema has a component.
    void flatten(const json &objectSchema, const json &values, const std::string &prefix,
                 std::vector<std::pair<std::string, json>> &out)
    {
      if(!values.is_object())
        throw AttributeError(AttributeError::Reason::Invalid, prefix,
                             fmt::format("Attribute values{} must be a json object, not {}", prefix.empty() ? "" : " for '" + prefix + "'", values.dump()));
      for(auto it = values.begin(); it != values.end(); ++it) {
        const std::string full = prefix.empty() ? it.key() : prefix + "." + it.key();
        const json *fragment = findFragment(objectSchema, full);
        if(fragment != nullptr && isComponent(*fragment) && it.value().is_object())
          flatten(objectSchema, it.value(), full, out);
        else
          out.emplace_back(full, it.value());
      }
    }

    std::string lowerCase(std::string_view text)
    {
      std::string out(text);
      std::ranges::transform(out, out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return out;
    }

    //! The choices of a menu: (value, title) from "oneOf" consts, or (value, value as text) from "enum".
    std::vector<std::pair<json, std::string>> menuChoices(const json &fragment)
    {
      std::vector<std::pair<json, std::string>> choices;
      if(auto oneOf = fragment.find("oneOf"); oneOf != fragment.end() && oneOf->is_array()) {
        for(const auto &option : *oneOf) {
          if(!option.contains("const"))
            continue;
          const json &value = option["const"];
          std::string title = option.value("title", value.is_string() ? value.get<std::string>() : value.dump());
          choices.emplace_back(value, std::move(title));
        }
      }
      if(auto en = fragment.find("enum"); en != fragment.end() && en->is_array()) {
        for(const auto &value : *en)
          choices.emplace_back(value, value.is_string() ? value.get<std::string>() : value.dump());
      }
      return choices;
    }

    std::string typeText(const json &fragment)
    {
      auto t = fragment.find("type");
      if(t == fragment.end())
        return "any";
      return t->is_string() ? t->get<std::string>() : t->dump();
    }

    std::string describeChoices(const std::vector<std::pair<json, std::string>> &choices)
    {
      std::string text;
      for(const auto &[value, title] : choices) {
        if(!text.empty())
          text += ", ";
        const std::string valueText = value.is_string() ? value.get<std::string>() : value.dump();
        text += valueText == title ? title : fmt::format("{} ({})", valueText, title);
      }
      return text;
    }

    std::optional<bool> parseBool(std::string_view text)
    {
      const std::string t = lowerCase(text);
      if(t == "1" || t == "true" || t == "on" || t == "yes")
        return true;
      if(t == "0" || t == "false" || t == "off" || t == "no")
        return false;
      return std::nullopt;
    }

    std::optional<json> parseNumber(std::string_view text, bool integer)
    {
      if(integer) {
        int64_t v = 0;
        auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
        if(ec == std::errc() && end == text.data() + text.size())
          return json(v);
        return std::nullopt;
      }
      double v = 0;
      auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
      if(ec == std::errc() && end == text.data() + text.size() && std::isfinite(v))
        return json(v);
      return std::nullopt;
    }

    std::vector<std::string> schemaTypes(const json &fragment)
    {
      std::vector<std::string> types;
      auto t = fragment.find("type");
      if(t == fragment.end())
        return types;
      if(t->is_string())
        types.push_back(t->get<std::string>());
      else if(t->is_array())
        for(const auto &x : *t)
          if(x.is_string())
            types.push_back(x.get<std::string>());
      return types;
    }

    bool matchesType(const std::string &type, const json &value)
    {
      if(type == "boolean")
        return value.is_boolean();
      if(type == "integer")
        return value.is_number_integer() || (value.is_number_float() && std::trunc(value.get<double>()) == value.get<double>());
      if(type == "number")
        return value.is_number();
      if(type == "string")
        return value.is_string();
      if(type == "object")
        return value.is_object();
      if(type == "array")
        return value.is_array();
      if(type == "null")
        return value.is_null();
      return false;
    }
  }// namespace

  // ---- Attributes ----

  nlohmann::json Attributes::schemaOf(std::string_view name) const
  {
    const json all = schema();
    const json *fragment = findFragment(all, name);
    if(fragment == nullptr)
      throwUnknown(name, all);
    return *fragment;
  }

  bool Attributes::has(std::string_view name) const
  {
    return findFragment(schema(), name) != nullptr;
  }

  namespace
  {
    json readValues(const Attributes &attrs, bool writableOnly)
    {
      const json all = attrs.schema();
      json out = json::object();
      for(const auto &name : leafNames(all)) {
        const json *fragment = findFragment(all, name);
        if(fragment == nullptr || isWriteOnly(*fragment) || (writableOnly && isReadOnly(*fragment)))
          continue;
        try {
          // A value an automatic mode is overriding isn't a setting, and apply() would refuse it.
          if(writableOnly && !attrs.state(name).value("active", true))
            continue;
          out[pointerFor(name)] = attrs.get(name);
        } catch(const std::exception &e) {
          // One unreadable attribute (some UVC firmware fails reads of volatile controls) mustn't lose the rest.
          SPDLOG_WARN("Attribute '{}' couldn't be read: {}", name, e.what());
        }
      }
      return out;
    }
  }// namespace

  nlohmann::json Attributes::values() const
  {
    return readValues(*this, false);
  }

  nlohmann::json Attributes::settings() const
  {
    return readValues(*this, true);
  }

  nlohmann::json Attributes::apply(const nlohmann::json &values)
  {
    const json all = schema();
    std::vector<std::pair<std::string, json>> settings;
    flatten(all, values, "", settings);

    // Check everything before setting anything.
    std::vector<std::pair<int, std::size_t>> order;
    for(std::size_t i = 0; i < settings.size(); ++i) {
      const auto &[name, value] = settings[i];
      const json *fragment = findFragment(all, name);
      if(fragment == nullptr)
        throwUnknown(name, all);
      if(isReadOnly(*fragment))
        throw AttributeError(AttributeError::Reason::ReadOnly, name, fmt::format("Attribute '{}' is read-only", name));
      if(auto why = validateAttributeValue(*fragment, value))
        throw AttributeError(AttributeError::Reason::Invalid, name, fmt::format("Attribute '{}': {}", name, *why));
      order.emplace_back(orderOf(*fragment), i);
    }
    std::ranges::stable_sort(order, [](const auto &a, const auto &b) { return a.first < b.first; });

    json effective = json::object();
    for(const auto &[ord, i] : order) {
      (void)ord;
      const auto &[name, value] = settings[i];
      effective[pointerFor(name)] = set(name, value);
    }
    return effective;
  }

  nlohmann::json Attributes::reset()
  {
    const json all = schema();
    std::vector<std::pair<int, std::string>> order;
    for(const auto &name : leafNames(all)) {
      const json *fragment = findFragment(all, name);
      if(fragment == nullptr || isReadOnly(*fragment) || !fragment->contains("default"))
        continue;
      order.emplace_back(orderOf(*fragment), name);
    }
    // Values before the modes that override them.
    std::ranges::stable_sort(order, [](const auto &a, const auto &b) { return a.first > b.first; });
    json effective = json::object();
    for(const auto &[ord, name] : order) {
      (void)ord;
      if(!state(name).value("active", true))
        continue;
      effective[pointerFor(name)] = set(name, findFragment(all, name)->at("default"));
    }
    return effective;
  }

  nlohmann::json Attributes::state(std::string_view name) const
  {
    (void)schemaOf(name);// Throws for an unknown name.
    return json {{"active", true}};
  }

  CallbackHandle Attributes::onChange(std::string_view name, ChangeCallbackT callback)
  {
    if(name.empty())
      return mCallbacks.add(std::move(callback));
    return mCallbacks.add([watch = std::string(name), callback = std::move(callback)](std::string_view changed, const json &value) {
      if(changed == watch || (changed.size() > watch.size() && changed.starts_with(watch) && changed[watch.size()] == '.'))
        callback(changed, value);
    });
  }

  void Attributes::notifyChange(std::string_view name, const nlohmann::json &value)
  {
    mCallbacks.call(name, value);
  }

  // ---- AttributeSet ----

  struct AttributeSet::Impl {
    struct Entry {
      json schema;
      GetterT getter;
      SetterT setter;
      StateT state;
      json value;
    };
    mutable std::mutex mutex;
    std::vector<std::string> order;      //!< Attribute names in the order added
    std::map<std::string, Entry, std::less<>> entries;
    std::vector<std::pair<std::string, std::shared_ptr<Attributes>>> components;
    std::vector<CallbackHandle> componentWatches;

    //! The component 'name' falls in, and the name within it.
    std::optional<std::pair<std::shared_ptr<Attributes>, std::string>> component(std::string_view name) const
    {
      for(const auto &[prefix, attrs] : components)
        if(name.size() > prefix.size() && name.starts_with(prefix) && name[prefix.size()] == '.')
          return std::make_pair(attrs, std::string(name.substr(prefix.size() + 1)));
      return std::nullopt;
    }
  };

  AttributeSet::AttributeSet()
      : mImpl(std::make_shared<Impl>())
  {}

  void AttributeSet::add(std::string name, nlohmann::json schema, GetterT getter, SetterT setter, StateT state)
  {
    if(!mImpl)
      mImpl = std::make_shared<Impl>();
    std::lock_guard lock(mImpl->mutex);
    Impl::Entry entry {std::move(schema), std::move(getter), std::move(setter), std::move(state), json()};
    entry.value = entry.schema.value("default", json());
    if(!mImpl->entries.contains(name))
      mImpl->order.push_back(name);
    mImpl->entries[name] = std::move(entry);
  }

  void AttributeSet::addComponent(std::string prefix, std::shared_ptr<Attributes> component)
  {
    if(!mImpl)
      mImpl = std::make_shared<Impl>();
    if(!component)
      return;
    // Pass on changes the component reports, under our name for them.
    auto handle = component->onChange("", [this, prefix](std::string_view name, const json &value) {
      notifyChange(prefix + "." + std::string(name), value);
    });
    std::lock_guard lock(mImpl->mutex);
    mImpl->components.emplace_back(std::move(prefix), std::move(component));
    mImpl->componentWatches.push_back(handle);
  }

  void AttributeSet::remove(std::string_view name)
  {
    if(!mImpl)
      return;
    std::lock_guard lock(mImpl->mutex);
    if(auto it = mImpl->entries.find(name); it != mImpl->entries.end()) {
      mImpl->entries.erase(it);
      std::erase(mImpl->order, std::string(name));
      return;
    }
    for(std::size_t i = 0; i < mImpl->components.size(); ++i) {
      if(mImpl->components[i].first == name) {
        mImpl->componentWatches[i].remove();
        mImpl->components.erase(mImpl->components.begin() + std::ptrdiff_t(i));
        mImpl->componentWatches.erase(mImpl->componentWatches.begin() + std::ptrdiff_t(i));
        return;
      }
    }
  }

  AttributeSet::~AttributeSet()
  {
    if(!mImpl)
      return;
    for(auto &handle : mImpl->componentWatches)
      handle.remove();
  }

  nlohmann::json AttributeSet::schema() const
  {
    json out = {{"type", "object"}, {"properties", json::object()}};
    if(!mImpl)
      return out;
    std::vector<std::pair<std::string, std::shared_ptr<Attributes>>> components;
    {
      std::lock_guard lock(mImpl->mutex);
      for(const auto &name : mImpl->order) {
        // A dotted name sits in a nested component object.
        json *at = &out;
        std::string_view rest = name;
        for(auto dot = rest.find('.'); dot != std::string_view::npos; dot = rest.find('.')) {
          json &sub = (*at)["properties"][std::string(rest.substr(0, dot))];
          if(!sub.is_object() || !sub.contains("properties"))
            sub = {{"type", "object"}, {"properties", json::object()}};
          at = &sub;
          rest = rest.substr(dot + 1);
        }
        (*at)["properties"][std::string(rest)] = mImpl->entries.at(name).schema;
      }
      components = mImpl->components;
    }
    for(const auto &[prefix, attrs] : components)
      out[schemaPointerFor(prefix)] = attrs->schema();
    return out;
  }

  nlohmann::json AttributeSet::get(std::string_view name) const
  {
    if(mImpl) {
      GetterT getter;
      {
        std::lock_guard lock(mImpl->mutex);
        if(auto it = mImpl->entries.find(name); it != mImpl->entries.end()) {
          if(!it->second.getter)
            return it->second.value;
          getter = it->second.getter;
        }
      }
      if(getter)
        return getter();
      if(auto comp = mImpl->component(name))
        return comp->first->get(comp->second);
    }
    throwUnknown(name, schema());
  }

  nlohmann::json AttributeSet::set(std::string_view name, const nlohmann::json &value)
  {
    if(mImpl) {
      std::optional<Impl::Entry> entry;
      {
        std::lock_guard lock(mImpl->mutex);
        if(auto it = mImpl->entries.find(name); it != mImpl->entries.end())
          entry = it->second;
      }
      if(entry) {
        if(isReadOnly(entry->schema))
          throw AttributeError(AttributeError::Reason::ReadOnly, std::string(name), fmt::format("Attribute '{}' is read-only", name));
        if(auto why = validateAttributeValue(entry->schema, value))
          throw AttributeError(AttributeError::Reason::Invalid, std::string(name), fmt::format("Attribute '{}': {}", name, *why));
        if(entry->state)
          if(const json state = entry->state(); !state.value("active", true))
            throw AttributeError(AttributeError::Reason::Inactive, std::string(name),
                                 fmt::format("Attribute '{}' is inactive: {}", name, state.value("reason", "an automatic mode is overriding it; turn that off first")));
        json effective = entry->setter ? entry->setter(value) : value;
        {
          std::lock_guard lock(mImpl->mutex);
          if(auto it = mImpl->entries.find(name); it != mImpl->entries.end())
            it->second.value = effective;
        }
        notifyChange(name, effective);
        return effective;
      }
      // The component tells us of the change, and we pass it on.
      if(auto comp = mImpl->component(name))
        return comp->first->set(comp->second, value);
    }
    throwUnknown(name, schema());
  }

  nlohmann::json AttributeSet::state(std::string_view name) const
  {
    if(mImpl) {
      StateT stateFn;
      bool found = false;
      {
        std::lock_guard lock(mImpl->mutex);
        if(auto it = mImpl->entries.find(name); it != mImpl->entries.end()) {
          found = true;
          stateFn = it->second.state;
        }
      }
      if(found)
        return stateFn ? stateFn() : json {{"active", true}};
      if(auto comp = mImpl->component(name))
        return comp->first->state(comp->second);
    }
    throwUnknown(name, schema());
  }

  // ---- chainAttributes ----

  namespace
  {
    class ChainedAttributes : public Attributes
    {
    public:
      ChainedAttributes(std::shared_ptr<Attributes> own, std::shared_ptr<Attributes> parent)
          : mOwn(std::move(own)),
            mParent(std::move(parent))
      {
        auto forward = [this](std::string_view name, const json &value) { notifyChange(name, value); };
        mWatches[0] = mOwn->onChange("", forward);
        mWatches[1] = mParent->onChange("", forward);
      }

      ~ChainedAttributes() override
      {
        mWatches[0].remove();
        mWatches[1].remove();
      }

      [[nodiscard]] json schema() const override
      {
        json out = mParent->schema();
        const json own = mOwn->schema();
        if(!out.contains("properties"))
          out = {{"type", "object"}, {"properties", json::object()}};
        if(auto props = own.find("properties"); props != own.end())
          for(auto it = props->begin(); it != props->end(); ++it)
            out["properties"][it.key()] = it.value();
        return out;
      }

      [[nodiscard]] json get(std::string_view name) const override { return pick(name).get(name); }
      json set(std::string_view name, const json &value) override { return pick(name).set(name, value); }
      [[nodiscard]] json state(std::string_view name) const override { return pick(name).state(name); }

    private:
      [[nodiscard]] Attributes &pick(std::string_view name) const
      {
        return mOwn->has(name) ? *mOwn : *mParent;
      }

      std::shared_ptr<Attributes> mOwn;
      std::shared_ptr<Attributes> mParent;
      CallbackHandle mWatches[2];
    };
  }// namespace

  std::shared_ptr<Attributes> chainAttributes(std::shared_ptr<Attributes> own, std::shared_ptr<Attributes> parent)
  {
    if(!own)
      return parent;
    if(!parent)
      return own;
    return std::make_shared<ChainedAttributes>(std::move(own), std::move(parent));
  }

  // ---- Validation and text ----

  std::optional<std::string> validateAttributeValue(const nlohmann::json &schema, const nlohmann::json &value)
  {
    if(auto c = schema.find("const"); c != schema.end() && *c != value)
      return fmt::format("{} isn't {}", value.dump(), c->dump());

    const auto types = schemaTypes(schema);
    if(!types.empty() && std::ranges::none_of(types, [&](const std::string &t) { return matchesType(t, value); }))
      return fmt::format("{} isn't of type {}", value.dump(), schema["type"].dump());

    if(value.is_number()) {
      const double v = value.get<double>();
      if(auto m = schema.find("minimum"); m != schema.end() && m->is_number() && v < m->get<double>())
        return fmt::format("{} is below the minimum {}", value.dump(), m->dump());
      if(auto m = schema.find("maximum"); m != schema.end() && m->is_number() && v > m->get<double>())
        return fmt::format("{} is above the maximum {}", value.dump(), m->dump());
      if(auto m = schema.find("exclusiveMinimum"); m != schema.end() && m->is_number() && v <= m->get<double>())
        return fmt::format("{} isn't above {}", value.dump(), m->dump());
      if(auto m = schema.find("exclusiveMaximum"); m != schema.end() && m->is_number() && v >= m->get<double>())
        return fmt::format("{} isn't below {}", value.dump(), m->dump());
    }

    // Compare numbers by value so 3 and 3.0 match.
    auto same = [](const json &a, const json &b) {
      if(a.is_number() && b.is_number())
        return a.get<double>() == b.get<double>();
      return a == b;
    };
    if(auto en = schema.find("enum"); en != schema.end() && en->is_array()) {
      if(std::ranges::none_of(*en, [&](const json &x) { return same(x, value); }))
        return fmt::format("{} isn't one of {}", value.dump(), describeChoices(menuChoices(json {{"enum", *en}})));
    }
    if(auto oneOf = schema.find("oneOf"); oneOf != schema.end() && oneOf->is_array()) {
      int matches = 0;
      for(const auto &option : *oneOf) {
        if(option.contains("const") ? same(option["const"], value) : !validateAttributeValue(option, value).has_value())
          ++matches;
      }
      if(matches != 1)
        return fmt::format("{} isn't one of {}", value.dump(), describeChoices(menuChoices(schema)));
    }

    if(value.is_array()) {
      if(auto items = schema.find("items"); items != schema.end() && items->is_object()) {
        for(std::size_t i = 0; i < value.size(); ++i)
          if(auto why = validateAttributeValue(*items, value[i]))
            return fmt::format("item {}: {}", i, *why);
      }
    }
    return std::nullopt;
  }

  std::string toAttributeName(std::string_view label)
  {
    std::string out;
    bool gap = false;
    for(char ch : label) {
      const auto c = static_cast<unsigned char>(ch);
      if(std::isalnum(c)) {
        if(gap)
          out += '_';
        gap = false;
        out += char(std::tolower(c));
      } else if(!out.empty()) {
        gap = true;
      }
    }
    return out;
  }

  nlohmann::json parseAttributeValue(std::string_view name, const nlohmann::json &schema, std::string_view text)
  {
    auto invalid = [&](const std::string &why) {
      return AttributeError(AttributeError::Reason::Invalid, std::string(name), fmt::format("Attribute '{}': {}", name, why));
    };
    const auto types = schemaTypes(schema);
    auto hasType = [&](std::string_view t) { return std::ranges::find(types, t) != types.end(); };

    std::optional<json> value;
    // A menu: a choice's value as text, its title, or the unique start of its title.
    const auto choices = menuChoices(schema);
    if(!choices.empty()) {
      const std::string wanted = toAttributeName(text);
      std::vector<json> starts;
      for(const auto &[choice, title] : choices) {
        const std::string valueText = choice.is_string() ? choice.get<std::string>() : choice.dump();
        const std::string titleName = toAttributeName(title);
        if(valueText == text || titleName == wanted || toAttributeName(valueText) == wanted) {
          value = choice;
          break;
        }
        if(!wanted.empty() && titleName.starts_with(wanted))
          starts.push_back(choice);
      }
      if(!value && starts.size() == 1)
        value = starts.front();
      if(!value)
        throw invalid(fmt::format("'{}' isn't one of {}", text, describeChoices(choices)));
    } else if(hasType("boolean")) {
      if(auto b = parseBool(text))
        value = *b;
    } else if(hasType("integer")) {
      value = parseNumber(text, true);
    } else if(hasType("number")) {
      value = parseNumber(text, false);
    } else if(hasType("string") || types.empty()) {
      value = std::string(text);
    } else {
      // An object or array: json text.
      try {
        value = json::parse(text);
      } catch(const json::exception &) {
        value.reset();
      }
    }
    if(!value)
      throw invalid(fmt::format("'{}' isn't {}", text, types.empty() ? std::string("a value") : "of type " + schema["type"].dump()));
    if(auto why = validateAttributeValue(schema, *value))
      throw invalid(*why);
    return *value;
  }

  nlohmann::json applyAttributeText(Attributes &attributes, const std::vector<std::pair<std::string, std::string>> &settings)
  {
    const json all = attributes.schema();
    json values = json::object();
    for(const auto &[name, text] : settings) {
      const json *fragment = findFragment(all, name);
      if(fragment == nullptr)
        throwUnknown(name, all);
      values[pointerFor(name)] = parseAttributeValue(name, *fragment, text);
    }
    return attributes.apply(values);
  }

  std::string describeAttributes(const Attributes &attributes)
  {
    const json all = attributes.schema();
    const auto names = leafNames(all);
    std::size_t width = 0;
    for(const auto &n : names)
      width = std::max(width, n.size());

    std::string text;
    for(const auto &name : names) {
      const json &fragment = *findFragment(all, name);
      std::string line = fmt::format("{:<{}}  {}", name, width, typeText(fragment));
      const auto choices = menuChoices(fragment);
      if(!choices.empty()) {
        line += ": " + describeChoices(choices);
      } else if(fragment.contains("minimum") || fragment.contains("maximum")) {
        line += fmt::format(" {}..{}", fragment.value("minimum", json()).dump(), fragment.value("maximum", json()).dump());
        if(auto step = fragment.find("x-step"); step != fragment.end() && *step != 1)
          line += fmt::format(" step {}", step->dump());
      }
      if(auto unit = fragment.find("x-unit"); unit != fragment.end())
        line += fmt::format(" ({})", unit->get<std::string>());
      if(!isWriteOnly(fragment)) {
        try {
          const json value = attributes.get(name);
          if(value.is_object() && value.size() > 4)
            line += fmt::format(" = {{{} values}}", value.size());// Too long for a line
          else
            line += " = " + value.dump();
        } catch(const std::exception &) {
          line += " = ?";
        }
      }
      if(auto def = fragment.find("default"); def != fragment.end())
        line += fmt::format("  (default {})", def->dump());
      std::vector<std::string> flags;
      if(isReadOnly(fragment))
        flags.emplace_back("read-only");
      if(isWriteOnly(fragment))
        flags.emplace_back("write-only");
      if(fragment.value("x-volatile", false))
        flags.emplace_back("volatile");
      try {
        if(!attributes.state(name).value("active", true))
          flags.emplace_back("inactive");
      } catch(const std::exception &) {
      }
      if(!flags.empty())
        line += " [" + joinNames(flags) + "]";
      if(auto title = fragment.find("title"); title != fragment.end())
        line += "  " + title->get<std::string>();
      text += line + "\n";
    }
    return text;
  }

}// namespace Ravl2
