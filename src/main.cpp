// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "cli_parser.h"
#include "config_loader.h"
#include "file_utils.h"
#include "json_utils.h"
#include "log_processor.h"
#include "options.h"
#include "path_validation.h"

#include "signal_handler.h"

#include <cstdio>
#include <exception>
#include <fstream>
#include <getopt.h> // For optind
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "composite_log_writer.h"
#include "html_log_writer.h"
#include "store_log_writer.h"
#include "markdown_log_writer.h"
#include "diff_engine.h"
#include "log_writer_factory.h"

namespace {

inline constexpr auto STDIN_SENTINEL = std::string_view{"-"};
inline constexpr auto TCP_SCHEME = std::string_view{"tcp://"};

std::string sanitize_input_path(std::string_view input) {
  if (input == STDIN_SENTINEL || input.starts_with(TCP_SCHEME)) {
    return std::string{input};
  }
  return path_validation::sanitize_path_for_file_access(input);
}

void setup_input_sources(Options& opt, int argc, char* argv[]) {
  opt.inputFiles.clear();
  for (int i = optind; i < argc; ++i) {
    opt.inputFiles.push_back(sanitize_input_path(argv[i]));
  }
  if (opt.inputFiles.empty()) {
    opt.inputFiles.emplace_back(STDIN_SENTINEL);
  }
  opt.filename = opt.inputFiles.front();
  opt.useStdin = (opt.filename == STDIN_SENTINEL);
  if (!opt.diffBaseline.empty()) {
    opt.diffBaseline = sanitize_input_path(opt.diffBaseline);
  }
}

// Helper to load into a writer
void load_into_writer(Options optCopy, const std::vector<std::string>& inputs, ILogWriter& writer) {
    optCopy.uniqueOutput = true; // Force unique for diff
    // Don't show progress for internal loading
    optCopy.showProgress = false; 
    
    class ReferenceLogWriter : public ILogWriter {
        ILogWriter& ref_;
    public:
        explicit ReferenceLogWriter(ILogWriter& ref) : ref_(ref) {}
        void writeEntry(const LogEntry& e) override { ref_.writeEntry(e); }
        void writeRaw(const std::string& s) override { ref_.writeRaw(s); }
        void writeStats(const LogStats& s) override { ref_.writeStats(s); }
        void setUseColor(bool b) override { ref_.setUseColor(b); }
        void writeStatsJson(const LogStats& s, const std::string& p) const override { ref_.writeStatsJson(s, p); }
        void flush() override { ref_.flush(); }
        void writeDiffSummary(const DiffEngine::DiffStats& stats) override { ref_.writeDiffSummary(stats); }
    };
    
    auto proxy = std::make_unique<ReferenceLogWriter>(writer);
    LogProcessor processor(optCopy, std::move(proxy));
    
    for (const auto& input : inputs) {
        if (signalHandler::isStopRequested()) break;
        optCopy.filename = input;
        optCopy.useStdin = (input == STDIN_SENTINEL);
        if (optCopy.useStdin) {
            processor.processStreamCFile(stdin);
        } else {
            auto stream = openInputFile(input);
            processor.processStream(*stream);
        }
    }
}

bool processDiff(const Options& opt) {
    StoreLogWriter baselineWriter;
    std::cerr << "Loading baseline: " << opt.diffBaseline << "...\n";
    try {
        load_into_writer(opt, {opt.diffBaseline}, baselineWriter);
    } catch (const std::exception& e) {
        std::cerr << "Error loading baseline: " << e.what() << "\n";
        return false;
    }

    StoreLogWriter targetWriter;
    std::cerr << "Loading target: ";
    for (std::size_t i = 0; i < opt.inputFiles.size(); ++i) {
        if (i > 0) std::cerr << ", ";
        std::cerr << opt.inputFiles[i];
    }
    std::cerr << "...\n";
    try {
        load_into_writer(opt, opt.inputFiles, targetWriter);
    } catch (const std::exception& e) {
        std::cerr << "Error loading target: " << e.what() << "\n";
        return false;
    }

    std::cerr << "Comparing...\n";
    auto result = DiffEngine::compare(baselineWriter.getEntries(), targetWriter.getEntries());
    auto stats = DiffEngine::computeStats(result);

    {
        CompositeLogWriter reports;
        if (!opt.htmlReport.empty()) {
            reports.add(std::make_unique<HtmlLogWriter>(opt.htmlReport));
        }
        if (!opt.markdownReport.empty()) {
            reports.add(std::make_unique<MarkdownLogWriter>(opt.markdownReport));
        }
        reports.writeDiffSummary(stats);
        for (const auto& e : result.newErrors) {
            reports.writeEntry(e);
        }
    }

    if (opt.jsonOutput) {
        DiffEngine::writeDiffJson(result, stats, std::cout);
        return flushOutput(std::cout);
    }

    std::cout << "\n=== Diff Report ===\n";
    std::cout << "Baseline: " << baselineWriter.getEntries().size() << " errors\n";
    std::cout << "Target:   " << targetWriter.getEntries().size() << " errors\n";
    std::cout << "-------------------\n";
    std::cout << "New Errors: " << stats.totalNew << "\n";
    std::cout << "Fixed Errors: " << stats.totalFixed << "\n";
    
    if (!result.newErrors.empty()) {
        std::cout << "\nNEW ERRORS LIST:\n";
        for (const auto& e : result.newErrors) {
            std::cout << "  [" << e.errorType << "] " << e.pid << "\n";
        }
    }
    return flushOutput(std::cout);
}

bool processInputFiles(Options& opt) {
  if (opt.inputFiles.empty()) {
    opt.inputFiles.push_back(opt.filename.empty() ? std::string(STDIN_SENTINEL) : opt.filename);
  }

  // Setup Writer(s)
  auto writer = LogWriterFactory::create(opt);

  // Create processor once to maintain stats/deduplication state across files
  LogProcessor processor(opt, std::move(writer));

  if (opt.monitorMemory) {
    reportMemoryUsage("starting processing", "all_inputs");
  }

  bool ok = true;
  for (const auto& file : opt.inputFiles) {
    if (signalHandler::isStopRequested()) break;
    opt.filename = file; // Update for error messages/logging
    opt.useStdin = (file == STDIN_SENTINEL);

    try {
      if (opt.useStdin) {
        processor.processStreamCFile(stdin);
      } else {
        auto stream = openInputFile(file); // Support .gz transparently
        processor.processStream(*stream);
      }
    } catch (const std::exception& e) {
      std::cerr << "Error processing file " << file << ": " << e.what() << "\n";
      ok = false;
    }
  }

  if (opt.monitorMemory) {
    reportMemoryUsage("completed processing", "all_inputs");
  }

  if (opt.showProgress || opt.monitorMemory) {
    processor.printStats(stderr);
  }
  processor.saveStatsJson();
  return ok;
}

} // namespace

void dump_config_to_file(const Options& opt, const std::string& path) {
  std::string json = "{\n";
  json += "  \"depth\": " + std::to_string(opt.depth) + ",\n";
  json += "  \"trim\": " + std::string(opt.trim ? "true" : "false") + ",\n";
  json += "  \"scrubRaw\": " + std::string(opt.scrubRaw ? "true" : "false") + ",\n";
  json += "  \"lines\": " + std::to_string(opt.contextLines) + ",\n";
  json += "  \"unique\": " + std::string(opt.uniqueOutput ? "true" : "false") + ",\n";
  json += "  \"jsonArray\": " + std::string(opt.jsonArray ? "true" : "false") + ",\n";
  json += "  \"maxErrors\": " + std::to_string(opt.filter.maxErrors) + ",\n";

  auto vec_to_json = [](const std::vector<std::string>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) {
      if (i > 0)
        s += ",";
      s += "\"" + json_utils::escape_string(v[i]) + "\"";
    }
    s += "]";
    return s;
  };

  json += "  \"filter\": {\n";
  json += "    \"excludeTypes\": " + vec_to_json(opt.filter.excludeTypes) + ",\n";
  json += "    \"includeSourcePaths\": " + vec_to_json(opt.filter.includeSourcePaths) + "\n";
  json += "  }\n";
  json += "}\n";

  FileHandle fh(path.c_str(), "w");
  if (!fh) {
    throw std::runtime_error("Failed to open dump file: " + path);
  }
  if (std::fwrite(json.data(), 1, json.size(), fh.get()) != json.size() ||
      std::fflush(fh.get()) != 0) {
    throw std::runtime_error("Failed to write dump file: " + path);
  }
}

// For the version and the help text; the writers check what they write.
void check_stdout() {
  if (std::fflush(stdout) != 0 || std::ferror(stdout)) {
    throw std::runtime_error("Could not write to the standard output");
  }
}

#include "exit_codes.h"

int main(int argc, char* argv[]) {
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);

  signalHandler::install();

  try {
    if (auto parsed = cli::parseArgs(argc, argv)) {
      auto& opt = *parsed;
      
      if (opt.version) {
          std::fprintf(stdout, "vglog-filter version %s\n", VERSION_STRING);
          check_stdout();
          return exit_codes::SUCCESS;
      }

      if (!opt.configFile.empty()) {
        Options config;
        config.configFile = opt.configFile;
        if (!ConfigLoader::load(config))
          return exit_codes::GENERIC_ERROR;
        config.cliFilter = std::move(opt.filter);
        opt = *cli::parseArgs(argc, argv, std::move(config));
        signalHandler::installReload();
      }
      setup_input_sources(opt, argc, argv);

      if (!opt.dumpConfig.empty()) {
        dump_config_to_file(opt, opt.dumpConfig);
        return exit_codes::SUCCESS;
      }

      opt.validate();

      const bool ok = opt.diffBaseline.empty() ? processInputFiles(opt) : processDiff(opt);
      if (outputFailed()) {
        std::fputs("Error: An output could not be written.\n", stderr);
        return exit_codes::GENERIC_ERROR;
      }
      if (!ok)
        return exit_codes::GENERIC_ERROR;
    } else {
      check_stdout();
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "Error: %s\n", e.what());
    return exit_codes::GENERIC_ERROR;
  }

  return signalHandler::isStopRequested() ? exit_codes::SIGNAL_INTERRUPT : exit_codes::SUCCESS;
}
