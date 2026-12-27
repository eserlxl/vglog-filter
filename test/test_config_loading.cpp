#include "config_loader.h"
#include "options.h"
#include "test_helpers.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

bool test_config_loading_json() {
  std::string filename = "test_config.json";
  {
      std::ofstream f(filename);
      f << R"({
          "sanitizer": "asan",
          "jobs": 4,
          "statsFile": "config_stats.json",
          "timeAfter": "00:00:01",
          "timeBefore": "00:00:03",
          "filter": {"minSeverity": "High"},
          "exclude": {
              "types": ["T1", "T2"], 
              "functions": ["f1"]
          },
          "include": {
              "pids": [100, 200]
          },
          "verbose": true
      })";
  }
  
  Options opt;
  opt.configFile = filename;
  opt.sanitizerType = SanitizerType::Valgrind;
  opt.jobs = 2;
  opt.statsFile = "old_stats.json";
  opt.filter.timeAfter = "00:00:02";
  opt.filter.minSeverity = LogEntry::Severity::Low;

  ConfigLoader::load(opt);
  
  std::remove(filename.c_str());
  
  TEST_ASSERT(opt.sanitizerType == SanitizerType::Asan, "Sanitizer from config");
  TEST_ASSERT(opt.jobs == 4, "Jobs from config");
  TEST_ASSERT(opt.statsFile == "config_stats.json", "Stats file from config");
  TEST_ASSERT(opt.verbose == true, "Verbose from config");
  TEST_ASSERT(opt.scrubRaw == false, "Verbose switches scrubRaw off when unset");
  TEST_ASSERT(opt.filter.timeAfter == "00:00:02", "CLI start time retained on reload");
  TEST_ASSERT(opt.filter.timeBefore == "00:00:03", "End time from config");
  TEST_ASSERT(opt.filter.minSeverity == LogEntry::Severity::Low, "CLI severity retained on reload");
  
  TEST_ASSERT(opt.filter.excludeTypes.size() == 2, "Exclude types count");
  TEST_ASSERT(opt.filter.excludeTypes[0] == "T1", "Exclude type 1");
  
  TEST_ASSERT(opt.filter.includePids.size() == 2, "Include PIDs count");
  TEST_ASSERT(opt.filter.includePids[0] == 100, "Include PID 1");
  
  TEST_PASS("Config Loading JSON");
  return true;
}

// The text of a config file and what the message about it has to name; an empty name means that the file is good.
bool test_refused_configs() {
  const std::string filename = "test_config_refused.json";
  const std::vector<std::pair<std::string, std::string>> rows = {
      {"{}", ""},
      {R"({"filter":{"maxErrors":2147483647}})", ""},
      {R"({"exclude":{},"timeAfter":"","markers":[]})", ""},
      {"", "JSON object (line 1, column 1)"},
      {"{broken", "JSON object (line 1, column 2)"},
      {"{\n  \"jobs\": 2,\n\n  }", "JSON object (line 4, column 3)"},
      {"[]", "JSON object (line 1, column 1)"},
      {R"({"jobs":1.5})", "JSON object (line 1, column 10)"},
      {R"({"verbose":true,"scrubRaw":true})", "verbose and scrubRaw cannot both be true. Remove scrubRaw"},
      {R"({"exlude":{"types":["X"]}})", "exlude"},
      {R"({"exlude":{}})", "exlude"},
      {R"({"exclude":{"typs":["X"]}})", "exclude.typs"},
      {R"({"include":{"pid":[1]}})", "include.pid"},
      {R"({"filter":{"maxError":5}})", "filter.maxError"},
      {R"({"outputFile":"x"})", "outputFile"},
      {R"({"depth":"3"})", "depth"},
      {R"({"trim":1})", "trim"},
      {R"({"trim":"bad"})", "Config key trim needs true or false"},
      {R"({"sanitizer":"bad"})", "Config key sanitizer needs one of \"auto\" \"valgrind\" \"asan\""},
      {R"({"statsFile":true})", "statsFile"},
      {R"({"statsFormat":"xml"})", "statsFormat"},
      {R"({"sanitizer":"tsan"})", "sanitizer"},
      {R"({"color":1})", "color"},
      {R"({"markers":"M"})", "markers"},
      {R"({"markers":[""]})", "markers"},
      {R"({"suppressions":["missing_test_config.supp"]})", "missing_test_config.supp"},
      {R"({"exclude":["X"]})", "exclude"},
      {R"({"exclude":{"types":[1]}})", "exclude.types"},
      {R"({"exclude":{"types":[""]}})", "exclude.types"},
      {R"({"include":{"pids":["7"]}})", "include.pids"},
      {R"({"include":{"threads":[-2]}})", "include.threads"},
      {R"({"filter":{"minSeverity":"high"}})", "filter.minSeverity"},
      {R"({"filter":{"minSeverity":false}})", "filter.minSeverity"},
      {R"({"filter":{"maxErrors":4294967296}})", "filter.maxErrors"},
      {R"({"jobs":-1})", "Config key jobs needs a whole number from 0 to 2147483647"},
      {R"({"jobs":0})", "jobs"},
      {R"({"jobs":257})", "jobs"},
      {R"({"depth":1001})", "depth"},
      {R"({"context":101})", "context"},
      {R"({"rotateBackups":1001})", "rotateBackups (--rotate-backups) must be from 0 to 1000"},
      {R"({"rotateSizeMb":1})", "rotateSizeMb"},
      {R"({"timeAfter":"bad-time"})", "bad-time"},
      {R"({"exclude":{"typesRegex":["("]}})", "Invalid regex '(' (--exclude-type-rx, exclude.typesRegex): "}};
  bool passed = true;
  for (const auto& [text, named] : rows) {
    std::ofstream(filename) << text;
    std::string error;
    try {
      Options opt;
      opt.configFile = filename;
      ConfigLoader::load(opt);
      opt.validate();
    } catch (const std::exception& e) {
      error = e.what();
    }
    if (error.empty() != named.empty() || error.find(named) == std::string::npos) {
      std::cerr << "FAIL: " << text << " gave the message: " << error << "\n";
      passed = false;
    }
  }
  std::remove(filename.c_str());
  return passed;
}

bool test_precedence() {
  const std::string filename = "test_config_verbose.json";
  const auto load = [&](const std::string& text) {
    std::ofstream(filename) << text;
    Options opt;
    opt.configFile = filename;
    ConfigLoader::load(opt);
    std::remove(filename.c_str());
    return opt;
  };
  TEST_ASSERT(!load(R"({"verbose":true})").scrubRaw, "verbose shows the raw lines, like -v");
  const auto json = [&](const std::string& text) {
    const Options opt = load(text);
    return std::vector<bool>{opt.jsonOutput, opt.jsonArray, opt.detailedJson};
  };
  TEST_ASSERT((json(R"({"json":true})") == std::vector<bool>{true, false, false}), "json alone");
  TEST_ASSERT((json(R"({"jsonArray":true})") == std::vector<bool>{true, true, false}), "jsonArray is JSON");
  TEST_ASSERT((json(R"({"detailedJson":true})") == std::vector<bool>{true, false, true}), "detailedJson is JSON");
  TEST_ASSERT(load(R"({"filter":{"minSeverity":""}})").filter.minSeverity == LogEntry::Severity::Unknown, "no severity");
  TEST_ASSERT(load(R"({"color":true})").colorMode == ColorMode::Always, "color true");
  TEST_ASSERT(load(R"({"color":false})").colorMode == ColorMode::Never, "color false");

  std::ofstream(filename) << R"({"timeBefore":"00:00:03"})";
  Options reloaded;
  reloaded.configFile = filename;
  reloaded.filter.timeBefore = "00:00:09";
  ConfigLoader::load(reloaded);
  std::remove(filename.c_str());
  TEST_ASSERT(reloaded.filter.timeBefore == "00:00:09", "CLI end time retained on reload");
  return true;
}

int main() {
  bool passed = true;
  passed &= test_config_loading_json();
  passed &= test_precedence();
  passed &= test_refused_configs();
  if (passed) {
      std::cout << "Config Loader Test Passed" << std::endl;
      return 0;
  }
  return 1;
}
