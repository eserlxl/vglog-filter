// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "cli_parser.h"
#include "config_loader.h"
#include "exit_codes.h"
#include "file_utils.h"
#include "log_processor.h"
#include "options.h"
#include "path_validation.h"

#include "signal_handler.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <getopt.h> // For optind
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

#include "composite_log_writer.h"
#include "csv_log_writer.h"
#include "html_log_writer.h"
#include "log_writer.h"
#include "stats_printer.h"
#include "store_log_writer.h"
#include "markdown_log_writer.h"
#include "yaml_log_writer.h"
#include "diff_engine.h"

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
  for (int i = optind; i < argc; ++i) {
    opt.inputFiles.push_back(sanitize_input_path(argv[i]));
  }
  if (opt.inputFiles.empty()) {
    opt.inputFiles.emplace_back(STDIN_SENTINEL);
  }
  if (!opt.diffBaseline.empty()) {
    opt.diffBaseline = sanitize_input_path(opt.diffBaseline);
  }
}

// An output empties its file when it is opened, so it must be neither an input nor another output. When no log is named
// and a terminal is the input, it can be the log: "--stats-json LOG".
void check_output_paths(const Options& opt, bool typing) {
  namespace fs = std::filesystem;
  std::error_code ec;
  std::vector<fs::path> used;
  for (const auto& input : opt.inputFiles) {
    used.emplace_back(input == STDIN_SENTINEL ? "/dev/stdin" : input);
  }
  if (!opt.diffBaseline.empty()) {
    used.emplace_back(opt.diffBaseline == STDIN_SENTINEL ? "/dev/stdin" : opt.diffBaseline);
  }

  const bool dumping = !opt.dumpConfig.empty();
  const bool comparing = !opt.diffBaseline.empty();
  // The shell can redirect the standard output into a file. A comparison reads both sides before it writes there, but
  // a report would empty the file with its result.
  if (comparing && !dumping) used.emplace_back("/dev/stdout");
  const std::string standardOutput = !comparing && !dumping && opt.outputFile.empty() ? "/dev/stdout" : "";
  for (const auto* name : {&standardOutput, &opt.outputFile, &opt.htmlReport, &opt.markdownReport,
                           &opt.csvOutput, &opt.yamlOutput, &opt.statsFile, &opt.dumpConfig}) {
    if (name->empty()) continue;
    if (dumping && name != &opt.dumpConfig) {
      used.emplace_back(*name);
      continue; // Only the dump is written, so the other names can coincide.
    }
    const fs::path output = *name;
    const auto type = fs::status(output, ec).type();
    if (type != fs::file_type::regular && type != fs::file_type::not_found) {
      continue; // nothing is lost in /dev/null or a pipe
    }
    if (typing && type == fs::file_type::regular && name != &standardOutput && name != &opt.dumpConfig) {
      throw std::runtime_error("No log is named, and the output file '" + *name + "' exists already. Use - to type a log");
    }
    const auto full = fs::weakly_canonical(fs::absolute(output), ec); // also for a file that does not exist yet
    for (const auto& other : used) {
      if ((!full.empty() && full == fs::weakly_canonical(fs::absolute(other), ec)) ||
          fs::equivalent(output, other, ec)) {
        throw std::runtime_error("The output file '" + (name == &standardOutput ? other.string() : *name) +
                                 "' is also an input or another output");
      }
    }
    used.push_back(output);
  }

  // Rotation renames FILE to FILE.1, FILE.1 to FILE.2 and so on, each over the file that has this name.
  if (opt.rotation.rotateSizeMb == 0) return;
  const auto output = fs::absolute(opt.outputFile);
  const auto folder = fs::weakly_canonical(output.parent_path(), ec);
  for (const auto& other : used) {
    if (dumping && other != opt.dumpConfig) continue;
    const auto full = fs::weakly_canonical(fs::absolute(other), ec);
    if (full.parent_path() != folder || full.stem() != output.filename()) continue;
    for (size_t i = 1; i <= opt.rotation.rotateBackups; ++i) {
      const auto number = "." + std::to_string(i);
      if (full.extension() == number) {
        throw std::runtime_error("The rotated output file '" + opt.outputFile + number +
                                 "' is also an input or another output");
      }
    }
  }
}

void read_input(LogProcessor& processor, const std::string& input) {
  const auto linesBefore = processor.getStats().linesRead;
  InputPipe pipe(nullptr, nullptr);
  std::ifstream file;
  try {
    if (input != STDIN_SENTINEL) pipe = openInputPipe(input);
    if (input != STDIN_SENTINEL && !pipe) file = path_validation::safe_ifstream(input);
  } catch (const std::exception&) {
    // A signal ended the wait for a connection, for the program that writes into a named pipe or for a slow file system.
    if (signalHandler::isStopRequested()) return;
    throw;
  }
  if (input == STDIN_SENTINEL) {
    if (isatty(STDIN_FILENO)) std::cerr << "Reading the log from the terminal. Ctrl+D ends it, -h shows the help.\n";
    processor.processStreamCFile(stdin);
  } else if (pipe) {
    processor.processStreamCFile(pipe.get());
    if (std::feof(pipe.get())) throwIfReadFailed(pipe.get_deleter()(pipe.release()) != 0);
  } else {
    processor.processStream(file);
  }
  // Valgrind always writes a banner, so an empty log means that it did not run or wrote to another place.
  if (processor.getStats().linesRead == linesBefore && !signalHandler::isStopRequested()) {
    std::cerr << "Warning: Nothing to read in '" << input << "'\n";
  }
}

void load_into_writer(Options optCopy, const std::vector<std::string>& inputs, ILogWriter& writer) {
    // Compare all unique errors even when filtering would stop early.
    optCopy.uniqueOutput = true;
    optCopy.filter.maxErrors = 0;
    optCopy.showProgress = false;
    LogProcessor processor(optCopy, writer);

    for (const auto& input : inputs) {
        if (signalHandler::isStopRequested()) break;
        try {
            read_input(processor, input);
        } catch (const std::exception& e) {
            if (inputs.size() == 1) throw;
            throw std::runtime_error(input + ": " + e.what());
        }
    }
}

void print_error_list(std::string_view heading, const std::vector<LogEntry>& errors) {
    if (errors.empty()) return;
    std::cout << "\n" << heading << ":\n";
    for (const auto& e : errors) {
        std::string place;
        if (const auto* frame = e.getPrimaryFrame()) {
            const std::string& location = frame->location;
            if (!frame->function.empty()) {
                place = " at " + frame->function + (location.empty() ? "" : " (" + location + ")");
            } else if (!location.empty()) {
                place = (location.starts_with("in ") ? " " : " at ") + location;
            }
        }
        // GitHub takes a '\r' for the end of a line and would read a command behind it.
        std::cout << "  [" << e.errorType << ']' << (e.pid != 0 ? ' ' + std::to_string(e.pid) : "")
                  << place.substr(0, place.find('\r')) << "\n";
    }
}

void addReports(CompositeLogWriter& writer, const Options& opt) {
  if (!opt.htmlReport.empty()) writer.add(std::make_unique<HtmlLogWriter>(opt.htmlReport));
  if (!opt.markdownReport.empty()) writer.add(std::make_unique<MarkdownLogWriter>(opt.markdownReport));
}

int processDiff(const Options& opt) {
    if (opt.diffBaseline == STDIN_SENTINEL &&
        std::ranges::find(opt.inputFiles, STDIN_SENTINEL) != opt.inputFiles.end()) {
        std::cerr << "Error: Cannot use stdin for both the diff baseline and a target.\n";
        return exit_codes::GENERIC_ERROR;
    }

    StoreLogWriter baselineWriter;
    Options baselineOpt = opt;
    baselineOpt.contextLines = 0; // The source files can have changed since.
    std::cerr << "Loading baseline: " << opt.diffBaseline << "...\n";
    try {
        load_into_writer(std::move(baselineOpt), {opt.diffBaseline}, baselineWriter);
    } catch (const std::exception& e) {
        std::cerr << "Error loading baseline: " << e.what() << "\n";
        return exit_codes::GENERIC_ERROR;
    }

    StoreLogWriter targetWriter;
    Options targetOpt = opt;
    if (opt.htmlReport.empty() && opt.markdownReport.empty()) targetOpt.contextLines = 0; // Text and JSON have no source lines.
    std::cerr << "Loading target: ";
    for (std::size_t i = 0; i < opt.inputFiles.size(); ++i) {
        if (i > 0) std::cerr << ", ";
        std::cerr << opt.inputFiles[i];
    }
    std::cerr << "...\n";
    try {
        load_into_writer(std::move(targetOpt), opt.inputFiles, targetWriter);
    } catch (const std::exception& e) {
        std::cerr << "Error loading target: " << e.what() << "\n";
        return exit_codes::GENERIC_ERROR;
    }
    // An error that was not read any more would count as fixed or new.
    if (signalHandler::isStopRequested()) return exit_codes::SUCCESS;

    std::cerr << "Comparing...\n";
    auto result = DiffEngine::compare(baselineWriter.getEntries(), targetWriter.getEntries());

    if (opt.jsonOutput) {
        DiffEngine::writeDiffJson(result, std::cout);
    } else {
        std::cout << "\n=== Diff Report ===\n";
        std::cout << "Baseline: " << baselineWriter.getEntries().size() << " errors\n";
        std::cout << "Target:   " << targetWriter.getEntries().size() << " errors\n";
        std::cout << "-------------------\n";
        std::cout << "New Errors: " << result.newErrors.size() << "\n";
        std::cout << "Fixed Errors: " << result.fixedErrors.size() << "\n";

        print_error_list("NEW ERRORS LIST", result.newErrors);
        print_error_list("FIXED ERRORS LIST", result.fixedErrors);
    }
    // Flush the result first because opening a report can fail.
    flushOutput(std::cout, "standard output");
    CompositeLogWriter reports;
    addReports(reports, opt);
    reports.writeDiffSummary(result);
    for (const auto& [title, errors] : {std::pair{"New Errors", &result.newErrors}, {"Fixed Errors", &result.fixedErrors}}) {
        if (errors->empty()) continue;
        reports.writeHeading(title);
        for (const auto& e : *errors) reports.writeEntry(e);
    }
    return opt.failOnNew && !result.newErrors.empty() ? exit_codes::NEW_ERRORS : exit_codes::SUCCESS;
}

bool processInputFiles(Options& opt) {
  // Open all outputs before reading input so a wrong name costs no work.
  FileHandle statsFile; // Close it after the writers finish.
  CompositeLogWriter writer;
  writer.add(std::make_unique<LogWriter>(opt));
  addReports(writer, opt);
  if (!opt.csvOutput.empty()) writer.add(std::make_unique<CsvLogWriter>(opt.csvOutput));
  if (!opt.yamlOutput.empty()) writer.add(std::make_unique<YamlLogWriter>(opt.yamlOutput));
  if (!opt.statsFile.empty()) {
    statsFile = FileHandle(path_validation::safe_fopen(opt.statsFile, "w"), {opt.statsFile});
  }

  // The text output alone neither compares errors nor counts them by kind.
  const bool signatures = opt.uniqueOutput || opt.jsonOutput || !opt.csvOutput.empty() || !opt.yamlOutput.empty() ||
                          !opt.htmlReport.empty() || !opt.markdownReport.empty() || !opt.statsFile.empty() ||
                          opt.showProgress || opt.monitorMemory;
  // Create processor once to maintain stats/deduplication state across files
  LogProcessor processor(opt, writer, signatures);

  const std::string input = opt.inputFiles.size() == 1 ? opt.inputFiles.front() : "all_inputs";
  if (opt.monitorMemory) {
    reportMemoryUsage("starting processing", input);
  }

  bool ok = true;
  for (const auto& file : opt.inputFiles) {
    if (signalHandler::isStopRequested() || processor.maxErrorsReached()) break;
    opt.filename = file; // Update for error messages/logging

    try {
      read_input(processor, file);
    } catch (const std::exception& e) {
      std::cerr << "Error processing file " << file << ": " << e.what() << "\n";
      ok = false;
    }
  }

  // Before the file with the statistics, because an error there must not cut the reports.
  const auto& stats = processor.getStats();
  writer.writeStats(stats);

  if (opt.monitorMemory) {
    reportMemoryUsage("completed processing", input);
  }

  if (opt.showProgress || opt.monitorMemory) {
    std::clearerr(stderr); // a lost progress line is no lost result
    if (opt.statsFormat == Options::StatsFormat::json) {
      StatsPrinter::printJson(stats, stderr, opt.detailedStats);
    } else {
      StatsPrinter::printText(stats, stderr);
    }
    if (std::ferror(stderr)) recordOutputFailure("standard error");
  }
  if (statsFile) {
    StatsPrinter::printJson(stats, statsFile.get(), opt.detailedStats);
    if (std::fflush(statsFile.get()) != 0 || std::ferror(statsFile.get())) recordOutputFailure(opt.statsFile);
  }
  return ok;
}

} // namespace

// For the version and the help text; the writers check what they write.
void check_stdout() {
  if (std::fflush(stdout) != 0 || std::ferror(stdout)) {
    throw std::runtime_error("Could not write to the standard output");
  }
}

int main(int argc, char* argv[]) {
  std::ios::sync_with_stdio(false);

  // A report must not get the number of a closed standard stream, or text and messages would end up in it.
  // A folder can be neither read nor written, also when it is opened again as /dev/stdout.
  for (const int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
    if (fcntl(fd, F_GETFD) == -1) open("/", O_RDONLY);
  }

  signalHandler::install();

  int exitCode = exit_codes::SUCCESS;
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
        ConfigLoader::load(config);
        config.cliFilter = std::move(opt.filter);
        opt = *cli::parseArgs(argc, argv, std::move(config));
        // The two sides of a comparison need the same filters.
        if (opt.diffBaseline.empty()) signalHandler::installReload();
      }
      setup_input_sources(opt, argc, argv);

      opt.validate();
      check_output_paths(opt, optind == argc && isatty(STDIN_FILENO));

      if (!opt.dumpConfig.empty()) {
        opt.dump(*openOutputFile(opt.dumpConfig));
      } else if (opt.diffBaseline.empty()) {
        if (!processInputFiles(opt)) exitCode = exit_codes::GENERIC_ERROR;
      } else {
        exitCode = processDiff(opt);
      }
    } else {
      check_stdout();
    }
  } catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << '\n';
    exitCode = exit_codes::GENERIC_ERROR;
  }
  FileCloser{"standard output"}(stdout);
  for (const auto& name : failedOutputs()) {
    std::cerr << "Error: Failed to write " << name << '\n';
    exitCode = exit_codes::GENERIC_ERROR;
  }
  if (exitCode == exit_codes::GENERIC_ERROR) return exit_codes::GENERIC_ERROR;
  if (signalHandler::isStopRequested()) return exit_codes::SIGNAL_INTERRUPT;
  return exitCode;
}
