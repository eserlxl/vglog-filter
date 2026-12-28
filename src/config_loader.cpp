#include "config_loader.h"
#include "json/json_parser.h"
#include "json/simple_json_builder.h"
#include "parsers/suppression_parser.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using JsonType = json::Value::Type;

// The format of the config file: Options::dump() writes and ConfigLoader::load() reads exactly these keys.
template <typename Opts, typename Visit>
void visitSettings(Opts& opt, Visit&& visit) {
  visit("depth", opt.depth);
  visit("context", opt.contextLines);
  visit("jobs", opt.jobs);
  visit("rotateSizeMb", opt.rotation.rotateSizeMb);
  visit("rotateBackups", opt.rotation.rotateBackups);
  visit("trim", opt.trim);
  visit("scrubRaw", opt.scrubRaw);
  visit("json", opt.jsonOutput);
  visit("jsonArray", opt.jsonArray);
  visit("detailedJson", opt.detailedJson);
  visit("detailedStats", opt.detailedStats);
  visit("unique", opt.uniqueOutput);
  visit("strict", opt.strictMode);
  visit("verbose", opt.verbose);
  visit("githubActions", opt.githubActions);
  visit("progress", opt.showProgress);
  visit("memory", opt.monitorMemory);
  visit("statsFormat", opt.statsFormat);
  visit("statsFile", opt.statsFile);
  visit("sanitizer", opt.sanitizerType);
  visit("color", opt.colorMode);
  visit("timeAfter", opt.filter.timeAfter);
  visit("timeBefore", opt.filter.timeBefore);
  visit("markers", opt.markers);
  visit("suppressions", opt.filter); // the names of the files, not their rules
  visit("exclude.types", opt.filter.excludeTypes);
  visit("exclude.functions", opt.filter.excludeFunctions);
  visit("exclude.files", opt.filter.excludeSourcePaths);
  visit("exclude.stack", opt.filter.excludeStackPatterns);
  visit("exclude.typesRegex", opt.filter.excludeTypesRegex);
  visit("exclude.functionsRegex", opt.filter.excludeFunctionsRegex);
  visit("exclude.pids", opt.filter.excludePids);
  visit("exclude.threads", opt.filter.excludeThreads);
  visit("include.types", opt.filter.includeTypes);
  visit("include.functions", opt.filter.includeFunctions);
  visit("include.files", opt.filter.includeSourcePaths);
  visit("include.stack", opt.filter.includeStackPatterns);
  visit("include.typesRegex", opt.filter.includeTypesRegex);
  visit("include.functionsRegex", opt.filter.includeFunctionsRegex);
  visit("include.pids", opt.filter.includePids);
  visit("include.threads", opt.filter.includeThreads);
  visit("filter.minSeverity", opt.filter.minSeverity);
  visit("filter.maxErrors", opt.filter.maxErrors);
}

[[noreturn]] void refuse(const std::string& key, const std::string& expected) {
  throw std::runtime_error("Config key " + key + " needs " + expected);
}

void read(const std::string& key, const json::Value& value, bool& field) {
  if (value.type != JsonType::Boolean) refuse(key, "true or false");
  field = value.boolVal;
}

template <typename Number>
  requires std::is_integral_v<Number>
void read(const std::string& key, const json::Value& value, Number& field) {
  constexpr int max = std::numeric_limits<int>::max();
  if (value.type != JsonType::Number || value.numberVal < 0 || value.numberVal > max)
    refuse(key, "a whole number from 0 to " + std::to_string(max));
  field = static_cast<Number>(value.numberVal);
}

void read(const std::string& key, const json::Value& value, std::string& field) {
  if (value.type != JsonType::String) refuse(key, "a text");
  field = value.stringVal;
}

void read(const std::string& key, const json::Value& value, std::optional<std::string>& field) {
  read(key, value, field.emplace());
  if (field->empty()) field.reset();
}

template <typename Enum>
  requires std::is_enum_v<Enum>
void read(const std::string& key, const json::Value& value, Enum& field) {
  if constexpr (std::is_same_v<Enum, ColorMode>) {
    if (value.type == JsonType::Boolean) {
      field = value.boolVal ? ColorMode::Always : ColorMode::Never;
      return;
    }
  }
  if (value.type == JsonType::String && parseEnum(value.stringVal, field)) return;
  refuse(key, enumChoices(field, true));
}

template <typename Item>
void read(const std::string& key, const json::Value& value, std::vector<Item>& field) {
  if (!value.isArray()) refuse(key, "a list");
  for (const auto& item : value.arrayVal) {
    // An empty text would match every line and every error.
    if (item.type == JsonType::String && item.stringVal.empty()) refuse(key, "texts that are not empty");
    read(key, item, field.emplace_back());
  }
}

void read(const std::string& key, const json::Value& value, FilterConfig& filter) {
  std::vector<std::string> files;
  read(key, value, files);
  for (const auto& file : files) SuppressionParser::parseFile(file, filter);
}

class Reader {
public:
  explicit Reader(const json::ObjectMap& root) {
    for (const auto& [key, value] : root) {
      if (key != "exclude" && key != "include" && key != "filter") {
        add(key, value);
        continue;
      }
      if (!value.isObject()) refuse(key, "an object");
      for (const auto& [inner, innerValue] : value.objectVal) add(key + "." + inner, innerValue);
    }
  }

  void operator()(const std::string& key, auto& field) {
    if (const auto node = values_.extract(key)) read(key, *node.mapped(), field);
  }

  void refuseTheRest() const {
    if (!values_.empty()) throw std::runtime_error("Unknown config key " + values_.begin()->first);
  }

private:
  // {"exclude.types": ...} is the same key as {"exclude": {"types": ...}}
  void add(const std::string& key, const json::Value& value) {
    if (!values_.emplace(key, &value).second) throw std::runtime_error("Config key " + key + " is given twice");
  }

  std::map<std::string, const json::Value*> values_;
};

class Writer {
public:
  void operator()(std::string_view key, const auto& field) {
    const auto dot = key.find('.');
    const auto section = dot == key.npos ? std::string_view{} : key.substr(0, dot);
    if (section != section_) {
      if (!section_.empty()) json_.endObject();
      if (!section.empty()) json_.startObject(section);
      section_ = section;
    }
    write(dot == key.npos ? key : key.substr(dot + 1), field);
  }

  std::string finish() {
    if (!section_.empty()) json_.endObject();
    return json_.str();
  }

private:
  template <typename Field>
  void write(std::string_view key, const Field& field) {
    if constexpr (std::is_same_v<Field, FilterConfig>) {
      write(key, field.suppressionFiles);
    } else if constexpr (std::is_same_v<Field, std::optional<std::string>>) {
      json_.add(key, field.value_or(""));
    } else if constexpr (std::is_enum_v<Field>) {
      for (const auto& [name, named] : namesOf(field)) {
        if (named == field) json_.add(key, name);
      }
    } else if constexpr (std::is_integral_v<Field> || std::is_same_v<Field, std::string>) {
      json_.add(key, field);
    } else {
      json_.startArray(key);
      for (const auto& item : field) json_.addElement(item);
      json_.endArray();
    }
  }

  json::Builder json_;
  std::string_view section_;
};

} // namespace

void ConfigLoader::load(Options& opt) {
  if (opt.configFile.empty())
    return;
  std::ostringstream buffer;
  std::ifstream f(opt.configFile);
  // Copying an empty stream buffer would set failbit.
  if (f.peek() != EOF) buffer << f.rdbuf();
  if (!f || !buffer) {
    throw std::runtime_error("Could not read config file " + opt.configFile + ": " + std::strerror(errno));
  }
  const auto text = buffer.view();
  size_t pos = 0;
  const auto root = json::Parser::parse(text, &pos);
  if (!root || !root->isObject()) {
    if (root) pos = text.find_first_not_of(" \t\r\n");
    const auto before = text.substr(0, pos);
    const auto line = std::ranges::count(before, '\n') + 1;
    const auto column = line == 1 ? pos + 1 : pos - before.rfind('\n');
    throw std::runtime_error("Config file " + opt.configFile + " is not a valid JSON object (line " +
                             std::to_string(line) + ", column " + std::to_string(column) + ")");
  }

  const FilterConfig given = opt.filter;
  Reader reader(root->objectVal);
  visitSettings(opt, reader);
  reader.refuseTheRest();

  if (opt.verbose) {
    if (!root->objectVal.contains("scrubRaw")) opt.scrubRaw = false; // like -v
    else if (opt.scrubRaw)
      throw std::runtime_error("Config keys verbose and scrubRaw cannot both be true. Remove scrubRaw to keep addresses.");
  }
  if (opt.jsonArray || opt.detailedJson) opt.jsonOutput = true; // like --json-array and --detailed-json
  // On a reload the filters of the command line are already there; they win.
  if (given.timeAfter) opt.filter.timeAfter = given.timeAfter;
  if (given.timeBefore) opt.filter.timeBefore = given.timeBefore;
  if (given.minSeverity != LogEntry::Severity::Unknown) opt.filter.minSeverity = given.minSeverity;
}

void Options::dump(std::ostream& out) const {
  Writer writer;
  visitSettings(*this, writer);
  out << writer.finish() << '\n';
}
