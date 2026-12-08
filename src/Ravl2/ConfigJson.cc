//
// Created by Charles Galambos on 07/03/2021.
//

#include "Ravl2/ConfigJson.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/Resource.hh"
#include <fstream>

#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{

  //! Load configuration from a file.
  Configuration::Configuration(const std::string_view &filename)
      : m_node(std::make_shared<ConfigNodeJSON>(filename))
  {}

  //! Load configuration from a JSON string
  Configuration Configuration::fromJSONString(const std::string_view &data)
  {
    nlohmann::json jsonData = nlohmann::json::parse(data);

    return Configuration(std::make_shared<ConfigNodeJSON>(jsonData));
  }

  // ----------------------------------------------------------

  ConfigNodeJSON::ConfigNodeJSON(std::string_view filename)
   : ConfigNode(filename)
  {
    ONDEBUG(SPDLOG_INFO("Reading config file '{}' ", filename));
    std::ifstream ifs;
    ifs.open(std::string(filename));
    if(!ifs.is_open()) {
      SPDLOG_ERROR("Failed to open file '{}' ", filename);
      throw std::runtime_error("Failed to open file.");
    }
    m_json = json::parse(ifs);
  }

  std::any ConfigNodeJSON::initNumber(const std::string_view &name,
                                      const std::string_view &description,
                                      int defaultValue,
                                      int min,
                                      int max)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = defaultValue;
      return ConfigNode::initNumber(name, description, defaultValue, min, max);
    }
    json const value = m_json[name];
    if(!value.is_number()) {
      SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a number in field.");
    }
    int val = value.template get<int>();
    if(val < min || val > max) {
      SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, val, max);
      throw std::out_of_range("Out of range.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  std::any ConfigNodeJSON::initNumber(const std::string_view &name,
				      const std::string_view &description,
				      unsigned defaultValue,
				      unsigned min,
				      unsigned max)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = defaultValue;
      return ConfigNode::initNumber(name, description, defaultValue, min, max);
    }
    json const value = m_json[name];
    if(!value.is_number()) {
      SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a number in field.");
    }
    unsigned val = value.template get<unsigned>();
    if(val < min || val > max) {
      SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, val, max);
      throw std::out_of_range("Out of range.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }


  std::any ConfigNodeJSON::initNumber(const std::string_view &name,
                                      const std::string_view &description,
                                      float defaultValue,
                                      float min,
                                      float max)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = static_cast<double>(defaultValue);
      return ConfigNode::initNumber(name, description, defaultValue, min, max);
    }
    json const value = m_json[name];
    if(!value.is_number()) {
      SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a number in field.");
    }
    float val = value.template get<float>();
    if(val < min || val > max) {
      SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, val, max);
      throw std::out_of_range("Out of range.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  std::any ConfigNodeJSON::initNumber(const std::string_view &name,
                                      const std::string_view &description,
                                      double defaultValue,
                                      double min,
                                      double max)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = static_cast<double>(defaultValue);
      return ConfigNode::initNumber(name, description, defaultValue, min, max);
    }
    json const value = m_json[name];
    if(!value.is_number()) {
      SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a number in field.");
    }
    double val = value.template get<double>();
    if(val < min || val > max) {
      SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, val, max);
      throw std::out_of_range("Out of range.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  std::any
  ConfigNodeJSON::initNumber(const std::string_view &name, const std::string_view &description, size_t defaultValue, size_t min, size_t max)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = defaultValue;
      return ConfigNode::initNumber(name, description, defaultValue, min, max);
    }
    json const value = m_json[name];
    if(!value.is_number()) {
      SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a number in field.");
    }
    size_t val = value.template get<size_t>();
    if(val < min || val > max) {
      SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, val, max);
      throw std::out_of_range("Out of range.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }
  
  //! Initialise a vector field
  std::any ConfigNodeJSON::initVector(const std::string_view &name, const std::string_view &description, float defaultValue, float min, float max,size_t size)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = std::vector<float>(size == std::numeric_limits<size_t>::max() ? 0 : size, defaultValue);
      return ConfigNode::initVector(name, description, defaultValue, min, max,size);
    }
    
    json const value = m_json[name];
    if(!value.is_array()) {
      SPDLOG_ERROR("Expected a array for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a array in field.");
    }
    std::vector<float> val;
    val.reserve(value.size());
    for(auto &v : value) {
      if(!v.is_number()) {
        SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, v.dump());
        throw std::runtime_error("Expected a number in field.");
      }
      float num = v.template get<float>();
      if(num < min || num > max) {
        SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, num, max);
        throw std::out_of_range("Out of range.");
      }
      val.push_back(num);
    }
    if(size != std::numeric_limits<size_t>::max() && val.size() != size) {
      SPDLOG_ERROR("Expected a vector of size {} for field {}.{}  got '{}'  ", size, rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a vector of size.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  //! Initialise a vector field
  std::any ConfigNodeJSON::initVector(const std::string_view &name, const std::string_view &description, int defaultValue, int min, int max,size_t size)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = std::vector<int>(size == std::numeric_limits<size_t>::max() ? 0 : size, defaultValue);
      return ConfigNode::initVector(name, description, defaultValue, min, max,size);
    }

    json const value = m_json[name];
    if(!value.is_array()) {
      SPDLOG_ERROR("Expected a array for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a array in field.");
    }
    std::vector<int> val;
    val.reserve(value.size());
    for(auto &v : value) {
      if(!v.is_number()) {
        SPDLOG_ERROR("Expected a number for field {}.{}  got '{}'  ", rootPathString(), name, v.dump());
        throw std::runtime_error("Expected a number in field.");
      }
      auto num = v.template get<int>();
      if(num < min || num > max) {
        SPDLOG_ERROR("Number for field {}.{} out of range. {} <= ({}) <= {}  ", rootPathString(), name, min, num, max);
        throw std::out_of_range("Out of range.");
      }
      val.push_back(num);
    }
    if(size != std::numeric_limits<size_t>::max() && val.size() != size) {
      SPDLOG_ERROR("Expected a vector of size {} for field {}.{}  got '{}'  ", size, rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a vector of size.");
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  
  std::any ConfigNodeJSON::initString(const std::string_view &name,
                                      const std::string_view &description,
                                      const std::string_view &defaultValue)
  {
    ONDEBUG(SPDLOG_INFO("initString for {} ", name));
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = std::string(defaultValue);
      return ConfigNode::initString(name, description, defaultValue);
    }
    json const value = m_json[name];
    if(!value.is_string()) {
      SPDLOG_ERROR("Expected a string for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a string in field.");
    }
    auto x = setChild(std::string(name), std::string(description), value.template get<std::string>());
    return x->value();
  }

  std::any ConfigNodeJSON::initStringVector(const std::string_view &name,
                                            const std::string_view &description)
  {
    // Absent → empty vector (matches the ConfigNode base default).
    if(m_json.find(name) == m_json.end()) {
      return ConfigNode::initStringVector(name, description);
    }
    json const value = m_json[name];
    if(!value.is_array()) {
      SPDLOG_ERROR("Expected a string array for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a string array in field.");
    }
    std::vector<std::string> val;
    val.reserve(value.size());
    for(auto const &v : value) {
      if(!v.is_string()) {
        SPDLOG_ERROR("Expected a string for element of field {}.{}  got '{}'  ", rootPathString(), name, v.dump());
        throw std::runtime_error("Expected a string in array element.");
      }
      val.push_back(v.template get<std::string>());
    }
    auto x = setChild(std::string(name), std::string(description), val);
    return x->value();
  }

  std::any ConfigNodeJSON::initBool(const std::string_view &name,
                                    const std::string_view &description,
                                    bool defaultValue)
  {
    // Just use the default value?
    if(m_json.find(name) == m_json.end()) {
      m_json[name] = defaultValue;
      return ConfigNode::initBool(name, description, defaultValue);
    }
    json value = m_json[name];
    if(!value.is_boolean()) {
      SPDLOG_ERROR("Expected a bool for field {}.{}  got '{}'  ", rootPathString(), name, value.dump());
      throw std::runtime_error("Expected a bool in field.");
    }
    auto x = setChild(std::string(name), std::string(description), value.template get<bool>());
    return x->value();
  }

  std::any ConfigNodeJSON::loadFile(std::string tname, const std::string_view &description, const std::type_info &type, std::string path)
  {
    if(path.empty()) {
      SPDLOG_ERROR("Failed to follow path '{}' from '{}'  Parent:{} ", path, rootPathString(), !m_parent);
      throw std::runtime_error("Failed to follow path ");
    }
    std::string filename = path;
    // FIXME: This may interact poorly with URL's.
    std::string::size_type pos = path.find(':');
    if(pos != std::string::npos) {
      std::string section = path.substr(0, pos);
      std::string resourceName = path.substr(pos + 1);
      filename = findFileResource(section, resourceName,false);
      if(filename.empty()) {
        SPDLOG_ERROR("Failed to find file '{}'   {} : {} ", path,section,resourceName);
        throw std::runtime_error("Failed to find file.");
      }
    } else {

    }
    std::any anObj;
    if(!ioLoad(anObj, filename, type, Ravl2::defaultLoadFormatHint(false))) {
      SPDLOG_ERROR("Failed to load file '{}' ", filename);
      throw std::runtime_error("Failed to load file.");
    }
    std::shared_ptr<ConfigNode> node = std::make_shared<ConfigNodeJSON>(*this,
                                            std::move(tname),
                                            std::string(description),
                                            std::move(anObj),
                                            path);
    m_children.emplace(node->name(), node);
    return node->value();
  }

  std::any ConfigNodeJSON::initObject(const std::string_view &name,
                                      const std::string_view &description,
                                      const std::type_info &type,
                                      const std::string_view &defaultType)
  {
    ONDEBUG(SPDLOG_INFO("initObject {} for handle type '{}'  with default type '{}'  ", name, type.name(), defaultType));
    // Check if the 'name' is actually a path separated by dots.

    std::string tname(name);
    json jvalue;
    std::shared_ptr<ConfigNode> node;
    if(m_json.find(tname) == m_json.end()) {
      // Try and use string as a path if string has a dot in it.
      if(tname.find('.') != std::string::npos) {
        jvalue = tname;
      } else if(!defaultType.empty() && defaultType != "default") {
        // Not in the file: make the default type with its default settings. (A misspelt field name still fails,
        // as an unused field.)
        jvalue = json::object();
      } else {
        SPDLOG_ERROR("Expected an object for {}{} of type '{}' in file '{}' ", rootPathString(), name, typeName(type),filename());
        throw std::runtime_error("Expected a object in field.");
      }
    } else {
      jvalue = m_json[tname];
    }
    if(jvalue.is_string()) {
      std::string path = jvalue.template get<std::string>();
      ONDEBUG(SPDLOG_INFO("Following path {} ", path));
      // Does the path start with '@' ?
      if(path[0] == '@') {
        // Yes, so it's a file name we want to load
        path = path.substr(1);
        return loadFile(tname, description, type, path);
      }
      ConfigNode *aNode = nullptr;
      // We have to start from the parent, else we'll just find this entry again.
      if(m_parent != nullptr) {
        aNode = m_parent->followPath(path, type);
      } else {
        ONDEBUG(SPDLOG_INFO("No parent so starting path {} from root", path));
        aNode = followPath(path, type);
      }
      if(aNode == nullptr) {
        SPDLOG_ERROR("Failed to follow path '{}' from '{}'  Parent:{} ", path, rootPathString(), !m_parent);
        throw std::runtime_error("Failed to follow path ");
      }
      ONDEBUG(SPDLOG_INFO("Found node {} with type {} ", aNode->rootPathString(), aNode->value().type().name()));
      return aNode->value();
    }
    node = std::make_shared<ConfigNodeJSON>(*this,
                                            std::move(tname),
                                            std::string(description),
                                            std::any(),
                                            jvalue);
    m_children.emplace(node->name(), node);
    node->flagAsUsed("_type");
    std::string typeName = jvalue.value("_type", std::string(defaultType));
    ONDEBUG(SPDLOG_INFO("initObject '{}' for handle type '{}'  with default type '{}'  ", name, typeName, defaultType));
    Configuration config(*node);
    std::any val = m_factory->create(type, typeName, config);
    node->setValue(std::move(val));
    if(type != typeid(void)) {
      config.checkAllFieldsUsed();
    }
    ONDEBUG(SPDLOG_INFO("Created: {} ", node->value().type().name()));
    return node->value();
  }

  //! Get list of child nodes.
  //!
  //! Only defined for JSON objects: each child carries the field name as its
  //! `name()`. Arrays and primitives have no meaningful name-keyed children,
  //! so calling `it.key()` on them would throw nlohmann's invalid_iterator.207
  //! deep inside the iterator — instead we refuse loudly here with the path
  //! and the actual type, so the caller learns what they did wrong.
  //!
  //! Primitive arrays (e.g. `"foo": ["a", "b"]`) should go through the
  //! type-specific primitive paths — `Configuration::getVector<std::string>`
  //! routes via `initStringVector`, and the numeric variants go through
  //! `initVector(float/int, ...)`. Arrays of factory-constructed objects
  //! aren't supported through this entry point today.
  std::vector<std::shared_ptr<ConfigNode>> ConfigNodeJSON::getChildNodes()
  {
    if(m_json.is_array()) {
      SPDLOG_ERROR("ConfigNodeJSON::getChildNodes: '{}' is a JSON array; arrays have no "
                   "name-keyed children. For string arrays use "
                   "Configuration::getVector<std::string>; for numeric arrays use "
                   "Configuration::getNumericVector / getPoint / getMatrix.",
                   rootPathString());
      throw std::runtime_error("ConfigNodeJSON::getChildNodes called on a JSON array");
    }
    // A JSON null is an absent/optional group: an absent `useGroup` key
    // (e.g. a markup image entry with no `annotations`) resolves to a null
    // child node, and the historical contract is "absent group → empty".
    // Only genuine primitives (number/string/bool) are a caller error here.
    if(!m_json.is_object() && !m_json.is_null()) {
      SPDLOG_ERROR("ConfigNodeJSON::getChildNodes: '{}' is a JSON {} (not an object); "
                   "cannot enumerate children.",
                   rootPathString(), m_json.type_name());
      throw std::runtime_error("ConfigNodeJSON::getChildNodes called on a non-object JSON node");
    }
    std::vector<std::shared_ptr<ConfigNode>> ret;
    ret.reserve(m_json.size());
    for(auto it = m_json.begin(); it != m_json.end(); ++it) {
      ret.emplace_back(std::make_shared<ConfigNodeJSON>(*this,
                                                        std::string(it.key()),
                                                        std::string(),
                                                        std::any(),
                                                        *it));
    }
    return ret;
  }

  std::shared_ptr<ConfigNode> ConfigNodeJSON::setChild(std::string &&name, std::string &&description, std::any &&value)
  {
    json jval = m_json[name];
    std::shared_ptr<ConfigNode> node = std::make_shared<ConfigNodeJSON>(*this, std::move(name), std::move(description), std::move(value), jval);
    m_children.emplace(node->name(), node);
    return node;
  }

  void ConfigNodeJSON::checkAllFieldsUsed() const
  {
    bool ret = true;
    for(json::const_iterator it = m_json.begin(); it != m_json.end(); ++it) {
      std::string key = it.key();
      // Skip keys starting with -
      if(!key.empty() && key[0] == '-')
        continue;
      if(!isUsed(key)) {
        SPDLOG_ERROR("Field '{}' is not used in {} ", key, rootPathString());
        ret = false;
      }
    }
    if(!ret) {
      throw std::runtime_error("Unused fields in configuration.");
    }
  }

  bool ConfigNodeJSON::hasChild(const std::string_view &name)
  {
    if(ConfigNode::hasChild(name))
      return true;
    return m_json.find(name) != m_json.end();
  }

  std::shared_ptr<ConfigNode>
  ConfigNodeJSON::makeChildNode(std::string &&name, std::string &&description, std::any &&value)
  {
    std::string theName(name);
    json childJson = m_json[theName];
    if(childJson.is_null()) {
      ONDEBUG(SPDLOG_WARN("Failed to find child node '{}' in {} ", name, rootPathString()));
    }
    return std::make_shared<ConfigNodeJSON>(*this, std::move(theName), std::move(description), std::move(value), childJson);
  }

}// namespace Ravl2