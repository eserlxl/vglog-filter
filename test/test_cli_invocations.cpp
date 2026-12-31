#include "file_utils.h"
#include "json/json_parser.h"
#include "test_helpers.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <regex>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
constexpr int EXIT_COMMAND_NOT_FOUND = 127;
constexpr int READ_BUFFER_SIZE = 128;
std::string programPath; // absolute, set in main()
bool inBackground = false; // start the program as a script does with "&", and with SIGCHLD ignored as well
} // namespace

// Helper to run vglog-filter in a subprocess and capture stdout (and stderr when mergeStderr is true).
// The test fails if the output contains the forbidden text (empty: not checked).
// An expectedExit below 0 is the signal that has to end the program, for example -SIGHUP.
// With signalBeforeEof >= 0 output must come while the input is still open; then beforeSignal is called, that signal is
// sent (0: none) and lateInput is written.
bool runCliTest(const std::string& testName, const std::vector<std::string>& args,
                const std::string& input, const std::string& expectedFragment,
                int expectedExit = 0, const std::string& forbidden = "",
                bool mergeStderr = true, std::string* capturedOutput = nullptr,
                int signalBeforeEof = -1, const std::function<void()>& beforeSignal = [] {},
                const std::string& lateInput = "") {
  int inputPipe[2];
  int outputPipe[2];

  if (pipe(inputPipe) == -1 || pipe(outputPipe) == -1) {
    perror("pipe");
    return false;
  }

  pid_t pid = fork();
  if (pid == -1) {
    perror("fork");
    return false;
  }

  if (pid == 0) {         // Child
    close(inputPipe[1]);  // Close write end of input
    close(outputPipe[0]); // Close read end of output

    dup2(inputPipe[0], STDIN_FILENO);
    dup2(outputPipe[1], STDOUT_FILENO);

    close(inputPipe[0]);
    close(outputPipe[1]);

    std::vector<const char*> cArgs;
    cArgs.push_back(programPath.c_str());
    for (const auto& arg : args) {
      cArgs.push_back(arg.c_str());
    }
    cArgs.push_back(nullptr);

    // Only here, so that the messages above still reach the test log.
    if (mergeStderr) {
      dup2(STDOUT_FILENO, STDERR_FILENO);
    } else {
      int devNull = open("/dev/null", O_WRONLY);
      if (devNull != -1) {
        dup2(devNull, STDERR_FILENO);
        close(devNull);
      }
    }
    alarm(60); // a program that hangs must not outlive this test
    for (const int signalNumber : {SIGHUP, SIGINT}) std::signal(signalNumber, SIG_DFL); // nohup and "&" leave them ignored
    if (inBackground) for (const int signalNumber : {SIGINT, SIGCHLD}) std::signal(signalNumber, SIG_IGN);
    setpgid(0, 0);
    execv(cArgs[0], const_cast<char* const*>(cArgs.data()));
    perror("execv");
    _exit(EXIT_COMMAND_NOT_FOUND);
  } else { // Parent
    close(inputPipe[0]);
    close(outputPipe[1]);

    // A program that ends before it has read everything is judged by its output.
    std::signal(SIGPIPE, SIG_IGN);
    const auto send = [&](const std::string& text) {
      if (write(inputPipe[1], text.data(), text.size()) == -1) perror("write");
    };
    send(input);
    pollfd output{outputPipe[0], POLLIN, 0};
    bool outputReady = signalBeforeEof < 0;
    if (!outputReady && poll(&output, 1, 30000) == 1 && (output.revents & POLLIN)) {
      beforeSignal();
      outputReady = kill(-pid, signalBeforeEof) == 0; // Ctrl+C reaches the program's children as well
      if (!lateInput.empty()) poll(nullptr, 0, 50); // the signal has to come while the program waits for input
      send(lateInput);
    }
    close(inputPipe[1]); // Close to signal EOF
    std::signal(SIGPIPE, SIG_DFL);

    // Read output
    std::string actualOutput;
    char buffer[READ_BUFFER_SIZE];
    ssize_t count;
    while ((count = read(outputPipe[0], buffer, sizeof(buffer))) > 0) {
      actualOutput.append(buffer, static_cast<size_t>(count));
    }
    close(outputPipe[0]);

    int status;
    waitpid(pid, &status, 0);
    if (capturedOutput != nullptr) {
      *capturedOutput = actualOutput;
    }

    if (!outputReady) {
      std::cerr << "FAIL: " << testName << " (no output before EOF)\n";
      return false;
    }

    if ((WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status)) == expectedExit) {
      const bool hasForbidden =
          !forbidden.empty() && actualOutput.find(forbidden) != std::string::npos;
      if (!hasForbidden && actualOutput.find(expectedFragment) != std::string::npos) {
        TEST_PASS(testName);
        return true;
      }
      std::cerr << "FAIL: " << testName << "\n";
      std::cerr << "  Expected substring: " << expectedFragment << "\n";
      std::cerr << "  Forbidden substring: " << forbidden << "\n";
      std::cerr << "  Actual output: " << actualOutput << "\n";
      return false;
    } else {
      std::cerr << "FAIL: " << testName << (WIFSIGNALED(status) ? " (ended by signal " : " (exited with ")
                << (WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status)) << ")\n";
      std::cerr << "  Actual output: " << actualOutput << "\n";
      return false;
    }
  }
}

// The endings of compressed files whose program is installed here.
std::vector<std::string> compressedEndings() {
  std::vector<std::string> endings;
  for (const auto& [tool, ending] : {std::pair<std::string, std::string>{"gzip", ".gz"}, {"zstd", ".zst"}}) {
    if (std::system(("command -v " + tool + " > /dev/null").c_str()) == 0) {
      endings.push_back(ending);
    } else {
      std::cout << "SKIP: " << tool << " is not installed\n";
    }
  }
  return endings;
}

// Every case has a gzip of its own. A compressed report that fails must leave the JSON array complete.
bool testCompressorFailures(const std::string& option) {
  char dir[] = "cli_invocations_gzip_XXXXXX";
  TEST_ASSERT(mkdtemp(dir), "CLI could not create a private gzip directory");
  const std::string prefix = std::string(dir) + "/";
  std::ofstream(prefix + "small.log") << "==1== Invalid read\n==1== Invalid write\n";
  std::ofstream(prefix + "large.log") << "==1== Invalid read " << std::string(256 * 1024, 'x')
                                      << "\n==1== Invalid write\n";
  const std::string program = "PATH=. \"" + programPath + "\" -k " + option + " report.gz ";
  const std::string toJson = program + "--json-array > out.json 2> err ";
  const struct {
    const char* gzip;
    std::string command;
    int expected;
  } cases[] = {
      {"exit 0", toJson + "< large.log", 1},
      {": > gone; exit 3", "{ until [ -e gone ]; do sleep 0.01; done; sleep 0.1; cat small.log; } | " + toJson, 1},
      {"/bin/cat; exit 3", toJson + "< large.log", 1},
      // The reader of standard output ends during the second large entry, after the report took the first one.
      {"/bin/cat", "{ cat large.log large.log | " + program + "2> err; echo $? > status; } | " +
                       "head -c 300000 > /dev/null; exit $(cat status)", 128 + SIGPIPE},
      // A signal while the compressor is slow and the pipe to it full: the report still gets the whole entry.
      {"PATH=/usr/bin:/bin; head -c 70000; sleep 0.2; kill -TERM $(cat pid); cat",
       "{ " + program + "> out.txt 2> err < large.log & echo $! > pid; wait $!; }", 130},
      // Check for blocked or ignored signals before a script interpreter can change them.
      {"", "VGLOG_TEST_MASK=1 " + program + "> out.txt 2> err < large.log", 0},
  };
  bool passed = true;
  for (const auto& test : cases) {
    std::filesystem::remove(prefix + "gzip");
    if (*test.gzip) {
      std::ofstream(prefix + "gzip") << "#!/bin/sh\n" << test.gzip << "\n";
      std::filesystem::permissions(prefix + "gzip", std::filesystem::perms::owner_all);
    } else {
      std::filesystem::create_symlink(std::filesystem::read_symlink("/proc/self/exe"), prefix + "gzip");
    }
    const auto previous = std::signal(SIGPIPE, SIG_DFL);
    const int status = std::system(("cd " + std::string(dir) + " && " + test.command).c_str());
    std::signal(SIGPIPE, previous);

    const auto entries = json::Parser::parse(read_file_to_string(prefix + "out.json"));
    const auto error = read_file_to_string(prefix + "err");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != test.expected ||
        error.contains("Error: Failed to write report.gz\n") != (test.expected == 1) ||
        (test.expected == 1 && (!entries || !entries->isArray() || entries->arrayVal.size() != 2)) ||
        ((test.expected == 130 || test.expected == 0) &&
         !read_file_to_string(prefix + "report.gz").contains(std::string(256 * 1024, 'x')))) {
      std::cerr << "FAIL: CLI " << option << " with a gzip that does \"" << test.gzip << "\" gave " << status << "\n"
                << error;
      passed = false;
    }
  }
  std::filesystem::remove_all(dir);
  return passed;
}

// Run this test program as gzip or zstd so we can check the signals at entry.
int standInCompressor(bool unpack) {
  if (unpack) {
    kill(0, std::getenv("VGLOG_TEST_CTRL_C") ? SIGINT : SIGHUP); // before the first entry
    std::cerr << "Still unpacking\n";
  } else {
    const bool maskOnly = std::getenv("VGLOG_TEST_MASK") != nullptr;
    sigset_t blocked;
    sigprocmask(SIG_BLOCK, nullptr, &blocked);
    for (const int number : {SIGHUP, SIGINT, SIGTERM}) {
      struct sigaction action{};
      sigaction(number, nullptr, &action);
      if (maskOnly) {
        if (!sigismember(&blocked, number) && action.sa_handler != SIG_IGN) return 1;
      } else if (getppid() != getpgrp() || !sigismember(&blocked, number) || action.sa_handler == SIG_IGN) {
        // runCliTest starts a new process group with none of the three ignored.
        std::cerr << "Expected a direct child with stop signals blocked at startup\n";
        return 1;
      }
    }
  }
  const auto stop = [](int number) {
    if (!std::getenv("VGLOG_TEST_STOPS")) return;
    poll(nullptr, 0, 200);
    kill(0, number);
  };
  stop(SIGINT); // the pipe is full, and the program waits in write()
  stop(SIGTERM);
  std::cerr << "ready\n"; // for outputs runCliTest sends Ctrl+C
  std::cout << std::cin.rdbuf();
  stop(SIGINT); // the program waits for our end
  stop(0);
  return 0;
}

bool testCompressorSignals() {
  char dir[] = "cli_invocations_signals_XXXXXX";
  TEST_ASSERT(mkdtemp(dir), "CLI could not create a private compressor directory");
  const std::string prefix = std::string(dir) + "/";
  for (const auto* name : {"gzip", "zstd"}) {
    std::filesystem::create_symlink(std::filesystem::read_symlink("/proc/self/exe"), prefix + name);
  }
  const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
  setenv("PATH", (prefix + ":" + path).c_str(), 1);

  const auto report = prefix + "report.gz";
  bool passed = runCliTest("CLI Compressor Startup", {"-k", "--csv-output", report, "-"}, "", "ready",
                           130, "Failed to write", true, nullptr, SIGINT);
  if (passed) passed &= expect_text("CLI Report At Startup", read_file_to_string(report),
                                   "Timestamp,PID,TID,ErrorType,SourceFile,Line,Function,Signature\n");
  const auto unread = prefix + "unread.gz"; // the program waits for a reader after it has started the first compressor
  TEST_ASSERT(mkfifo(unread.c_str(), 0600) == 0, "CLI could not make a named pipe");
  passed &= runCliTest("CLI Stop Without A Reader", {"-k", "--csv-output", report, "--yaml-output", unread, "-"}, "",
                       "Failed to open file: " + unread, 1, "", true, nullptr, SIGINT, [] { poll(nullptr, 0, 200); });
  std::ofstream(prefix + "config") << "{}";
  std::ofstream(prefix + "input.gz") << "==1== Invalid read\n";
  passed &= runCliTest("CLI Reload During Unpacking", {"-k", "--config", prefix + "config", prefix + "input.gz"},
                       "", "Invalid read", 0, "Input is incomplete");
  passed &= runCliTest("CLI Hang-Up During Unpacking", {"-k", prefix + "input.gz"}, "", "", -SIGHUP, "Still unpacking");
  setenv("VGLOG_TEST_CTRL_C", "1", 1);
  passed &= runCliTest("CLI Ctrl+C During Unpacking", {"-k", prefix + "input.gz"}, "", "", 130, "Still unpacking");
  inBackground = true;
  passed &= runCliTest("CLI Ctrl+C For Another Program", {"-k", prefix + "input.gz"}, "", "Invalid read", 0, "Input is incomplete");
  inBackground = false;
  unsetenv("VGLOG_TEST_CTRL_C");
  const auto slow = prefix + "slow.zst", log = prefix + "log"; // with a report that the pipe cannot take
  std::ofstream(log) << "==1== Invalid read of size 4\n==1==    at 0x1: " << std::string(200000, 'f') << " (a.c:1)\n";
  setenv("VGLOG_TEST_STOPS", "1", 1);
  passed &= runCliTest("CLI Three Stops During A Report", {"-k", "--html-report", slow, log}, "", "", 130, "Failed to write");
  unsetenv("VGLOG_TEST_STOPS");
  if (!read_file_to_string(slow).ends_with("</html>")) {
    std::cerr << "FAIL: CLI Three Stops During A Report: the report is incomplete\n";
    passed = false;
  }
  setenv("PATH", path.c_str(), 1);
  std::filesystem::remove_all(dir);
  return passed;
}

bool testLiveTcpInput(bool ipv6, bool reset) {
  const std::string name = ipv6 ? "CLI Live IPv6 Input" :
                           reset ? "CLI TCP Connection Reset" : "CLI Live TCP Input";
  const int server = socket(ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sockaddr_in6 addr6{};
  addr6.sin6_family = AF_INET6;
  addr6.sin6_addr = in6addr_loopback;
  auto* address = ipv6 ? reinterpret_cast<sockaddr*>(&addr6) : reinterpret_cast<sockaddr*>(&addr);
  socklen_t addrLen = ipv6 ? sizeof(addr6) : sizeof(addr);
  if (server < 0 || bind(server, address, addrLen) != 0) {
    if (server >= 0) close(server);
    std::cout << "SKIP: " << name << " could not bind a loopback socket\n";
    return true;
  }

  int outputPipe[2];
  if (getsockname(server, address, &addrLen) != 0 ||
      listen(server, 1) != 0 || pipe(outputPipe) != 0) {
    perror(name.c_str());
    close(server);
    return false;
  }
  const bool named = !ipv6 && !reset && gethostbyname("localhost") != nullptr;
  const std::string uri = std::string("tcp://") + (ipv6 ? "[::1]" : named ? "localhost" : "127.0.0.1") + ":" +
                          std::to_string(ntohs(ipv6 ? addr6.sin6_port : addr.sin_port));
  const pid_t pid = fork();
  if (pid == -1) {
    perror("fork");
    close(outputPipe[0]);
    close(outputPipe[1]);
    close(server);
    return false;
  }
  if (pid == 0) {
    close(outputPipe[0]);
    if (dup2(outputPipe[1], STDOUT_FILENO) == -1) _exit(EXIT_COMMAND_NOT_FOUND);
    if (reset && dup2(outputPipe[1], STDERR_FILENO) == -1) _exit(EXIT_COMMAND_NOT_FOUND);
    close(outputPipe[1]);
    alarm(60);
    execl(programPath.c_str(), programPath.c_str(), "-k", uri.c_str(), static_cast<char*>(nullptr));
    _exit(EXIT_COMMAND_NOT_FOUND);
  }
  close(outputPipe[1]);

  pollfd listener{server, POLLIN, 0};
  int peer = poll(&listener, 1, 30000) == 1 && (listener.revents & POLLIN)
                 ? accept(server, nullptr, nullptr)
                 : -1;
  close(server);

  const std::string input = "==1== Invalid read\n==1== \n";
  const std::string expected = "==1== Invalid read\n\n";
  std::string actual;
  char buffer[READ_BUFFER_SIZE];
  if (peer >= 0 && send(peer, input.data(), input.size(), MSG_NOSIGNAL) ==
                       static_cast<ssize_t>(input.size())) {
    pollfd output{outputPipe[0], POLLIN, 0};
    while (actual.size() < expected.size() && poll(&output, 1, 30000) == 1 &&
           (output.revents & POLLIN)) {
      const auto count = read(outputPipe[0], buffer, sizeof(buffer));
      if (count <= 0) break;
      actual.append(buffer, static_cast<size_t>(count));
    }
  }

  bool stopped;
  if (reset && actual == expected) {
    const linger abortive{1, 0};
    stopped = setsockopt(peer, SOL_SOCKET, SO_LINGER, &abortive, sizeof(abortive)) == 0;
    close(peer);
    peer = -1;
  } else {
    stopped = kill(pid, actual == expected ? SIGTERM : SIGKILL) == 0;
  }
  std::string trailing;
  for (ssize_t count; (count = read(outputPipe[0], buffer, sizeof(buffer))) > 0;)
    trailing.append(buffer, static_cast<size_t>(count));
  close(outputPipe[0]);
  int status = 0;
  const bool exited = waitpid(pid, &status, 0) == pid;
  if (peer >= 0) close(peer);

  TEST_ASSERT(actual == expected, name << " expected one complete entry while connected");
  TEST_ASSERT(stopped && exited && WIFEXITED(status) && WEXITSTATUS(status) == (reset ? 1 : 130),
              name << " unexpected exit status " << status << "\n" << trailing);
  TEST_ASSERT(reset ? trailing.contains("Input is incomplete") : trailing.empty(), name << "\n" << trailing);
  TEST_PASS(name);
  return true;
}

bool testValgrindParagraphs() {
  const std::string read = "==1== Invalid read of size 4\n==1==    at 0x1: f (m.c:1)\n";
  const std::string fishy =
      "==1== Argument 'size' of function malloc has a fishy (possibly negative) value\n"
      "==1==    at 0x2: g (m.c:2)\n";
  const std::string zeroSize = "==1== realloc() with size 0\n==1==    at 0x3: h (m.c:3)\n";
  const std::string alignment =
      "==1== Invalid alignment value: 3 (should be power of 2)\n==1==    at 0x4: i (m.c:4)\n";
  const std::string summary = "==1== ERROR SUMMARY: 4 errors from 4 contexts\n";
  const std::string blank = "==1== \n";
  const std::string memcheck = read + blank + fishy + blank + zeroSize + blank + alignment + blank;
  const std::string errors =
      "==1== Invalid read of size 4\n==1==    f (m.c:1)\n\n"
      "==1== Argument 'size' of function malloc has a fishy (possibly negative) value\n"
      "==1==    g (m.c:2)\n\n"
      "==1== realloc() with size 0\n==1==    h (m.c:3)\n\n"
      "==1== Invalid alignment value: 3 (should be power of 2)\n==1==    i (m.c:4)\n\n";
  bool passed = runCliTest("CLI Memcheck Error Paragraphs", {"-k"}, memcheck + summary, errors + summary);
  passed &= runCliTest("CLI Tab After PID And Timestamped Headline",
                       {"-k", "--include-thread", "2", "--detailed-json"},
                       "==7==\tThread 2:\n==00:00:00:01.234 7== Invalid read\n",
                       "\"timestamp\":\"00:00:00:01.234\"");
  passed &= runCliTest("CLI Ignores Malformed Valgrind Prefixes", {"-k", "--strict"},
                       "==1:2== Invalid write\n==1:2x34== Invalid write\n==12 34== Invalid write\n"
                       "==== Invalid write\n==\n" + read,
                       "Invalid read of size 4", 0, "Invalid write");
  for (const std::string headline :
       {"realloc() with size 0", "Uninitialised byte(s) found during client check request",
        "Unaddressable byte(s) found during client check request", "Illegal memory pool address",
        "Argument 'size' of function malloc has a fishy (possibly negative) value: -1",
        "Invalid alignment value: 3 (should be power of 2)", "Invalid size value: 0",
        "aligned_alloc() invalid size value: 7", "Unsafe allocation with size of zero",
        "Possible data race during read of size 4", "Conflicting load by thread 3",
        "Conflicting store by thread 3", "Mutex not locked by calling thread",
        "Thread #1 unlocked a not-locked lock", "Syscall param write(buf) points to uninitialised byte(s)",
        "Use of uninitialised value of size 8", "16 bytes in 1 blocks are definitely lost in loss record 1 of 1",
        "Invalid free() / delete / delete[] / realloc()", "Jump to the invalid address stated on the next line",
        "Source and destination overlap in memcpy(8)"}) {
    passed &= runCliTest("CLI Valgrind Error After Warning (" + headline + ")", {"-k", "--detailed-json"},
                         "==1== WARNING: new redirection conflicts with existing -- ignoring it\n==1== " +
                             headline + "\n==1==    at 0x1: h (m.c:3)\n==1== \n",
                         "\"errorType\":\"" + headline + "\"", 0, "WARNING");
  }
  // This takes minutes when the headline is searched again at every empty line.
  std::string longHeadline = "==1== " + std::string(200000, '=') + " Possible data race during read\n";
  for (int i = 0; i < 60000; ++i) longHeadline += "==1== a\n==1== \n";
  passed &= runCliTest("CLI Long Headline", {"-k", "--json"}, longHeadline, "", 0, "record");
  passed &= runCliTest("CLI Live Paragraph", {"-k"}, zeroSize + "==1==\n",
                       "==1== realloc() with size 0\n==1==    h (m.c:3)\n\n", 0, "", true, nullptr, 0);
  const auto untilItWaits = [] { usleep(200000); }; // a signal just before read() or open() would not end the wait
  for (const int signalNumber : {SIGINT, SIGTERM}) {
    passed &= runCliTest("CLI Interrupted", {"-k", "--json-array"}, zeroSize + "==1==\n", "h (m.c:LINE)\\n\"}]",
                         130, "", true, nullptr, signalNumber, untilItWaits);
  }
  passed &= runCliTest("CLI Interrupted Without -k", {"-p"}, zeroSize + "==1==\n" + std::string(1024 * 1024, 'x') + "\n",
                       "realloc() with size 0", 130, "", true, nullptr, SIGINT, untilItWaits);
  const std::string program = std::exchange(programPath, "/bin/sh");
  passed &= runCliTest("CLI Ctrl+C In The Background", {"-c", "trap '' INT; exec \"$0\" -k", program}, zeroSize + "==1==\n",
                       "late (m.c:4)", 0, "", true, nullptr, SIGINT, untilItWaits,
                       "==1== Invalid read of size 4\n==1==    at 0x1: late (m.c:4)\n");
  programPath = program;
  // The signal reaches the compressor as well. SIGHUP only lets this program read its config file again.
  const char* config = "cli_invocations_interrupted.json";
  std::ofstream(config) << "{}";
  for (const std::string& ending : compressedEndings()) {
    for (const auto& [signalNumber, code] : {std::pair{SIGINT, 130}, {SIGTERM, 130}, {SIGHUP, 0}}) {
      const std::string report = "cli_invocations_interrupted.csv" + ending;
      passed &= runCliTest("CLI Interrupted With Report " + report,
                           {"-k", "--config", config, "--csv-output", report}, zeroSize + "==1==\n",
                           "realloc() with size 0", code, "", true, nullptr, signalNumber);
      const std::string records = read_pipe(openInputPipe(report));
      if (!records.ends_with(",1,1,realloc() with size 0,m.c,3,h,\"realloc() with size 0\nh (m.c:LINE)\n\"\n")) {
        std::cerr << "FAIL: " << report << " holds after signal " << signalNumber << ":\n" << records << "\n";
        passed = false;
      }
      std::filesystem::remove(report);
    }
  }
  std::filesystem::remove(config);
  // A program that writes its log into a named pipe can go on for hours without an error, or start later.
  const char* fifo = "cli_invocations_fifo";
  std::filesystem::remove(fifo); // a run that was killed leaves it behind
  TEST_ASSERT(mkfifo(fifo, 0600) == 0, "CLI could not make a named pipe");
  const int writer = open(fifo, O_RDWR | O_CLOEXEC);
  std::ofstream(fifo) << zeroSize << "==1==\n";
  passed &= runCliTest("CLI Interrupted Named Pipe", {"-k", fifo}, "", "realloc() with size 0",
                       130, "", true, nullptr, SIGTERM, untilItWaits);
  close(writer);
  const auto waitForWriter = [&](const std::string& name) {
    return runCliTest("CLI Interrupted Wait For A Writer " + name, {"-k", "-M", name}, "", "starting processing",
                      130, "Failed to open", true, nullptr, SIGTERM, untilItWaits);
  };
  passed &= waitForWriter(fifo);
  const std::string packed = std::string(fifo) + ".gz"; // here it waits before it starts gzip
  std::filesystem::rename(fifo, packed);
  passed &= waitForWriter(packed);
  std::filesystem::remove(packed);

  const std::string heap =
      "==1== HEAP SUMMARY:\n"
      "==1==     in use at exit: 8 bytes in 1 blocks\n"
      "==1==   total heap usage: 1 allocs, 0 frees, 8 bytes allocated\n";
  const std::string leak =
      "==1== LEAK SUMMARY:\n"
      "==1==    definitely lost: 8 bytes in 1 blocks\n"
      "==1==    indirectly lost: 0 bytes in 0 blocks\n"
      "==1==      possibly lost: 0 bytes in 0 blocks\n"
      "==1==    still reachable: 0 bytes in 0 blocks\n"
      "==1==         suppressed: 0 bytes in 0 blocks\n"
      "==1== Reachable blocks (those to which a pointer was found) are not shown.\n";
  passed &= runCliTest("CLI Complete Heap and Leak Summaries", {"-k"},
                       heap + "==1== \n" + leak, heap + "\n" + leak + "\n");

  const std::string fdTrace =
      "==1==    at 0x1: f (m.c:1)\n==1==    by 0x2: g (m.c:2)\n"
      "==1==    by 0x3: h (m.c:3)\n==1==    by 0x4: main (m.c:4)\n";
  const std::string fdSummary = "==1== FILE DESCRIPTORS: 6 open (3 inherited) at exit.\n";
  const std::string fdLog =
      "==1== WARNING: new redirection conflicts with existing -- ignoring it\n"
      "==1== File descriptor 3: already closed\n" + fdTrace +
      "==1==  Previously closed\n" + fdTrace +
      "==1==  Originally opened\n" + fdTrace +
      "==1== File descriptor -1 Invalid file descriptor\n" + fdTrace + read + fdSummary +
      "==1== Open AF_INET socket 5: unbound\n" + fdTrace +
      "==1== Open AF_UNIX socket 4: unbound\n" + fdTrace +
      "==1== Open file descriptor 3: data.txt\n" + fdTrace;
  passed &= runCliTest("CLI File Descriptor Summary", {"-k", "-v"}, fdLog,
                       read + "\n" + fdSummary + "\n==1== Open AF_INET socket 5:");
  passed &= runCliTest("CLI Inherited Descriptor Is Text", {"-k", "--json-array"},
                       "==1== Open file descriptor 3: data.txt\n==1==    <inherited from parent>\n==1== \n", "[]");
  std::string fdOutput;
  passed &= runCliTest("CLI Adjacent Descriptor Errors", {"-k", "--detailed-json", "--json-array"},
                       fdLog, "Previously closed", 0, "FILE DESCRIPTORS", true, &fdOutput);
  const auto entries = json::Parser::parse(fdOutput);
  const std::vector<std::string> types = {
      "File descriptor 3: already closed", "File descriptor -1 Invalid file descriptor",
      "Invalid read of size 4", "Open AF_INET socket 5: unbound", "Open AF_UNIX socket 4: unbound",
      "Open file descriptor 3: data.txt"};
  TEST_ASSERT(entries && entries->arrayVal.size() == types.size(), "CLI descriptor errors\n" << fdOutput);
  for (std::size_t i = 0; i < types.size(); ++i) {
    const auto& entry = entries->arrayVal[i].objectVal;
    TEST_ASSERT(entry.contains("errorType") && entry.at("errorType").stringVal == types[i],
                "CLI expected " << types[i] << "\n" << fdOutput);
  }
  const auto& closed = entries->arrayVal.front().objectVal;
  TEST_ASSERT(closed.contains("frames") && closed.at("frames").arrayVal.size() == 12,
              "CLI closed descriptor frames\n" << fdOutput);
  const std::vector<std::string> fdCsv{"-k", "--csv-output", "/dev/stdout"};
  // helgrind --track-destroy=all, no empty line stands between the locks
  const std::string leftLocks = "==1== 2 lock(s) were not destroyed before exit.\n"
      "==1== Undestroyed mutex at address 0x10c080, first observed at:\n==1==    at 0x1: a (n.c:5)\n"
      "==1== Undestroyed rwlock at address 0x10c040, first observed at:\n==1==    at 0x2: b (n.c:6)\n==1== \n";
  passed &= runCliTest("CLI First Lock of a List", fdCsv, leftLocks,
                       ",1,1,\"Undestroyed mutex at address , first observed at:\",n.c,5,a,", 0, ",1,1,2 lock(s)");
  passed &= runCliTest("CLI Second Lock of a List", fdCsv, leftLocks,
                       ",1,1,\"Undestroyed rwlock at address , first observed at:\",n.c,6,b,");
  const std::string pfSockets = fdSummary +
      "==1== Open pf-16 socket 3\n==1==    at 0x1: a (n.c:5)\n"
      "==1== Open pf-17 socket 4\n==1==    at 0x2: b (n.c:6)\n==1== \n";
  passed &= runCliTest("CLI First Socket of Another Family", fdCsv, pfSockets,
                       ",1,1,Open pf-16 socket 3,n.c,5,a,", 0, ",1,1,FILE DESCRIPTORS");
  passed &= runCliTest("CLI Second Socket of Another Family", fdCsv, pfSockets,
                       ",1,1,Open pf-17 socket 4,n.c,6,b,");
  const std::string plainSockets = fdSummary +
      "==1== Open socket 3:\n==1==    at 0x1: a (n.c:5)\n"
      "==1== Open socket 4:\n==1==    at 0x2: b (n.c:6)\n==1== \n";
  passed &= runCliTest("CLI First Socket Without Address", fdCsv, plainSockets,
                       ",1,1,Open socket 3:,n.c,5,a,", 0, ",1,1,FILE DESCRIPTORS");
  passed &= runCliTest("CLI Second Socket Without Address", fdCsv, plainSockets,
                       ",1,1,Open socket 4:,n.c,6,b,");

  const std::string mixed =
      "==42== Invalid write of size 4\n"
      "==7== Conflicting load by thread 1\n"
      "==42==    f (a.c:1)\n"
      "Program output\n\n"
      "==7==    g (b.c:2)\n"
      "==7==\r\n"
      "==7== Conflicting store by thread 2\n"
      "==42==    main (a.c:3)\n"
      "==7==    h (b.c:4)\n";
  const std::string mixedOutput =
      "==7== Conflicting load by thread 1\n==7==    g (b.c:2)\n\n"
      "==42== Invalid write of size 4\n==42==    f (a.c:1)\n==42==    main (a.c:3)\n\n"
      "==7== Conflicting store by thread 2\n==7==    h (b.c:4)\n\n";
  const std::string twoProcesses =
      "==1== realloc() with size 0\n==1==    h (m.c:3)\n\n==1== ERROR SUMMARY: 1 errors from 1 contexts\n\n"
      "==2== realloc() with size 0\n==2==    h (m.c:3)\n\n==2== ERROR SUMMARY: 1 errors from 1 contexts\n\n";
  passed &= runCliTest("CLI One Process After Another", {"-k"},
                       "==1== realloc() with size 0\n==1==    at 0x3: h (m.c:3)\n==1== \n"
                       "==1== ERROR SUMMARY: 1 errors from 1 contexts\n"
                       "==2== realloc() with size 0\n==2==    at 0x3: h (m.c:3)\n==2== \n"
                       "==2== ERROR SUMMARY: 1 errors from 1 contexts\n",
                       twoProcesses);
  const std::string threads =
      "==1== Invalid read of size 4\n==1==    at 0x1: f (m.c:1)\n"
      "==1== Thread 2 pool worker:\n==1== Invalid write of size 4\n==1==    at 0x2: g (m.c:2)\n==1== \n"
      "==2== Invalid read of size 4\n==2==    at 0x3: p (m.c:3)\n==2== \n"
      "==1== Thread 1: Invalid read of size 8\n==1==    at 0x4: i (m.c:4)\n==1== \n"
      "==1== Invalid write of size 8\n==1==    at 0x5: h (m.c:5)\n==1== \n"
      "==1== Thread 1:\n==1== Invalid read of size 16\n==1==    at 0x6: k (m.c:6)\n";
  passed &= runCliTest("CLI Thread Line Above Headline", {"-k", "--strict"}, threads,
                       "==1==    f (m.c:1)\n\n==1== Thread 2 pool worker:\n"
                       "==1== Invalid write of size 4\n==1==    g (m.c:2)\n\n");
  passed &= runCliTest("CLI Thread Line Type", {"-k", "--csv-output", "/dev/stdout"}, threads,
                       ",1,2,Invalid write of size 4,m.c,2,g,");
  const std::string threadOne =
      "==1== Invalid read of size 4\n==1==    f (m.c:1)\n\n"
      "==2== Invalid read of size 4\n==2==    p (m.c:3)\n\n"
      "==1== Thread 1: Invalid read of size 8\n==1==    i (m.c:4)\n\n"
      "==1== Thread 1:\n==1== Invalid read of size 16\n==1==    k (m.c:6)\n\n";
  const std::string threadTwo =
      "==1== Thread 2 pool worker:\n==1== Invalid write of size 4\n==1==    g (m.c:2)\n\n"
      "==1== Invalid write of size 8\n==1==    h (m.c:5)\n\n";
  passed &= runCliTest("CLI Include Thread 1", {"-k", "--include-thread", "1"}, threads,
                       threadOne, 0, "Invalid write");
  passed &= runCliTest("CLI Thread Line Above Another", {"-k", "--github-actions", "--include-thread", "3"},
                       "==1== Thread 2:\n==1== Thread 3:\n==1== Invalid read of size 4\n==1==    at 0x1: f (m.c:1)\n",
                       "line=1,title=Invalid read of size 4::==1== Invalid read of size 4\n");
  // No empty line stands below an error of valgrind --track-fds=yes, and later versions can have other words for it.
  passed &= runCliTest("CLI Thread Line Above New Error", {"-k", "-p"},
                       "==1== Thread 2:\n==1== Descriptor 3 is already closed\n==1==    at 0x1: f (m.c:1)\n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (m.c:2)\n",
                       "Blocks Found:    2\n");
  passed &= runCliTest("CLI Exclude Thread 2", {"-k", "--exclude-thread", "2"}, threads,
                       threadOne, 0, "Invalid write");
  // When the error below a thread line is left out, the line moves to the next error of that thread.
  passed &= runCliTest("CLI Thread Line Of A Filtered Error", {"-k", "--exclude-function", "g"}, threads,
                       "==1== Thread 2 pool worker:\n==1== Invalid write of size 8\n==1==    h (m.c:5)\n\n"
                       "==1== Thread 1:\n==1== Invalid read of size 16\n");
  passed &= runCliTest("CLI Thread Line Of A Duplicate", {"-k", "--unique"},
                       threads + "==1== \n==1== Thread 2:\n==1== Invalid write of size 4\n==1==    at 0x2: g (m.c:2)\n==1== \n"
                       "==1== Invalid free()\n==1==    at 0x7: x (m.c:7)\n==1== \n"
                       "==1== Invalid free()\n==1==    at 0x8: y (m.c:8)\n",
                       "==1== Thread 2:\n==1== Invalid free()\n==1==    x (m.c:7)\n\n"
                       "==1== Invalid free()\n==1==    y (m.c:8)\n\n");
  const std::string runBefore = "cli_invocations_run_before.log", nextRun = "cli_invocations_next_run.log";
  for (const std::string thread : {"Thread 1:", "Thread 2:"}) {
    const std::string leftOut = "==1== " + thread + "\n==1== Invalid read\n==1==    at 0x1: f (m.c:1)\n==1== \n";
    const std::string next = "==1== Invalid write\n==1==    at 0x1: g (m.c:2)\n";
    passed &= runCliTest("CLI Thread Line Of The Run Before", {"-k", "--exclude-function", "f"},
                         leftOut + "==1== Using Valgrind-3\n==1== \n" + next, "==1== Invalid write\n", 0, thread);
    std::ofstream(runBefore) << leftOut;
    std::ofstream(nextRun) << next;
    for (const std::string& input : {nextRun, std::string("-")}) {
      passed &= runCliTest("CLI Thread Line Of The Input Before", {"-k", "--exclude-function", "f", runBefore, input},
                           next, "==1== Invalid write\n", 0, thread);
    }
  }
  std::filesystem::remove(runBefore);
  std::filesystem::remove(nextRun);
  passed &= runCliTest("CLI Thread Line Once", {"-k", "--exclude-function", "f"},
                       "==1== Thread 2:\n==1== Invalid read\n==1==    at 0x1: f (m.c:1)\n==1== \n"
                       "==1== Thread 2:\n==1== Invalid write\n==1==    at 0x1: g (m.c:2)\n==1== \n"
                       "==1== Invalid free()\n==1==    at 0x1: h (m.c:3)\n",
                       "==1==    g (m.c:2)\n\n==1== Invalid free()\n");
  // The summary belongs to the process, not to the thread of the last error.
  passed &= runCliTest("CLI Include Thread 1 Without Summary", {"-k", "--include-thread", "1"},
                       threads + "==1== \n" + summary, threadOne, 0, "ERROR SUMMARY");
  passed &= runCliTest("CLI Exclude Thread 1 With Summary", {"-k", "--exclude-thread", "1"},
                       threads + "==1== \n" + summary, summary, 0, "Invalid read");
  std::string noThread;
  passed &= runCliTest("CLI Exclude Two Threads", {"-k", "--exclude-thread", "1", "--exclude-thread", "2"},
                       threads, "", 0, "", true, &noThread);
  passed &= expect_text("CLI Exclude Two Threads Output", noThread, "");
  // In a container every run can have the same process number.
  passed &= runCliTest("CLI Sanitizer Main Thread", {"-k", "--include-thread", "0"},
                       "==7==ERROR: AddressSanitizer: attempting double-free on 0x1 in thread T1:\n    #0 0x2 in f a.c:1\n"
                       "==8==ERROR: AddressSanitizer: SEGV on unknown address 0x1 (pc 0x2 bp 0x3 sp 0x4 T0)\n"
                       "    #0 0x2 in g a.c:2\n==9==ERROR: LeakSanitizer: detected memory leaks\n\n"
                       "Direct leak of 4 byte(s) in 1 object(s) allocated from:\n    #0 0x2 in h a.c:1\n",
                       "    #0 0xADDR in g a.c:2\n", 0, "a.c:1");
  passed &= runCliTest("CLI Thread Of The Next Run", {"-k", "--include-thread", "2"},
                       "==1== Thread 2:\n==2== Thread 2:\n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: first (m.c:1)\n==1== \n"
                       "==1== Using Valgrind-3.25.1 and LibVEX; rerun with -h for copyright info\n==1== \n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: second (m.c:2)\n==1== \n"
                       "==2== Invalid read of size 4\n==2==    at 0x1: third (Using Valgrind-3.c:3)\n==2== \n",
                       "==1==    first (m.c:1)\n\n==2== Thread 2:\n==2== Invalid read of size 4\n"
                       "==2==    third (Using Valgrind-3.c:3)\n", 0, "second");

  // Helgrind writes one error in several paragraphs and names the locks of a race above its headline.
  const auto lock = [](const std::string& place) {
    return "==1==  Lock at 0x9 was first observed\n==1==    at 0x5: " + place +
           "\n==1==  Address 0x9 is 0 bytes inside data symbol \"m\"\n==1== \n";
  };
  const std::string access =
      "==1== Possible data race during read of size 4 at 0x10 by thread #3\n"
      "==1== Locks held: 1, at address 0x9\n==1==    at 0x1: reader (r.c:1)\n";
  const std::string conflict =
      "==1== This conflicts with a previous write of size 4 by thread #2\n"
      "==1== Locks held: none\n==1==    at 0x2: writer (r.c:2)\n";
  const std::string note = "==1==  Address 0x10 is 0 bytes inside data symbol \"n\"\n";
  const std::string race = access + "==1== \n" + conflict + note + "==1== \n";
  const std::string order =
      "==1== Thread #3: lock order \"0x1 before 0x2\" violated\n==1== \n"
      "==1== Observed (incorrect) order is: acquisition of lock at 0x2\n==1==    at 0x1: second (r.c:5)\n==1== \n"
      "==1==  followed by a later acquisition of lock at 0x1\n==1==    at 0x2: second (r.c:6)\n==1== \n"
      "==1== Required order was established by acquisition of lock at 0x1\n==1==    at 0x3: first (r.c:7)\n==1== \n"
      "==1==  followed by a later acquisition of lock at 0x2\n==1==    at 0x4: first (r.c:8)\n==1== \n" +
      lock("init (r.c:3)") + lock("init (r.c:4)");
  // The text output shows an empty line of Valgrind without its prefix.
  const auto shown = [](std::string text) {
    for (auto pos = text.find("==1== \n"); pos != text.npos; pos = text.find("==1== \n", pos)) text.erase(pos, 6);
    return text;
  };
  passed &= runCliTest("CLI Helgrind Race With Locks", {"-k", "-v", "--include-thread", "3"},
                       "==1== ----\n==1== \n" + lock("init (r.c:3)") + lock("init (r.c:4)") + race + read,
                       shown(race + lock("init (r.c:3)") + lock("init (r.c:4)") + read));
  // Valgrind writes "Thread 3:" only where the thread changes. An excerpt of a log can begin below that line.
  for (const std::string operation : {"load", "store"}) {
    passed &= runCliTest("CLI Thread In The Headline Of DRD: " + operation, {"-k", "--include-thread", "3"},
                         "==1== Conflicting " + operation + " by thread 3 at 0x10c040 size 4\n==1==    at 0x1: f (r.c:1)\n"
                         "==1== Other segment start (thread 2)\n==1==    at 0x2: g (r.c:2)\n==1== \n" + read,
                         "==1==    g (r.c:2)\n\n==1== Invalid read");
  }
  passed &= runCliTest("CLI Owner Of A Mutex In DRD", {"-k", "--include-thread", "1"},
                       "==1== Destroying condition variable that is being waited upon: cond 0x10c040, mutex 0x10c080 "
                       "locked by thread 3\n==1==    at 0x1: f (r.c:1)\n==1== \n",
                       "Destroying condition variable");
  // The threads of a pool run into the same race in every order.
  for (const auto& [before, after, kind] : std::vector<std::array<std::string, 3>>{
           {"Possible data race during read of size 4 at 0x10 by thread #", "",
            "Possible data race during read of size 4 at  by thread #N"},
           {"Thread #", ": Exiting thread still holds 1 lock", "Thread #N: Exiting thread still holds 1 lock"},
           {"Mutex not locked by calling thread: mutex 0x10, recursion count 1, owner ", ".",
            "Mutex not locked by calling thread: mutex , recursion count 1, owner N."},
           {"Conflicting load by thread ", " at 0x10 size 4", "Conflicting load by thread N at  size 4"}}) {
    const auto error = [&](const char* thread) {
      return "==1== " + before + thread + after + "\n==1==    at 0x1: reader (r.c:1)\n==1== Other segment start (thread " +
             thread + ")\n==1== \n";
    };
    passed &= runCliTest("CLI Same Error Of Another Thread: " + kind, {"-k", "--json", "--unique", "-d", "0"},
                         error("3") + error("15"),
                         "\"signature\":\"" + kind + "\\nreader (r.c:LINE)\\nOther segment start (thread N)\\n\"}\n", 0, before + "15");
  }
  // The number and the name of a file can be others in the next run.
  for (const auto& [first, second, kind] : std::vector<std::array<std::string, 3>>{
           {"Open file descriptor 3: /tmp/a", "Open file descriptor 14:", "Open file descriptor"},
           {"Open AF_INET6 socket 3: <unbound> <-> <unbound>", "Open AF_INET6 socket 4: [::1]:80 <-> [::1]:9",
            "Open AF_INET6 socket"},
           {"Open pf-16 socket 3", "Open pf-16 socket 14", "Open pf-16 socket"},
           {"File descriptor 3: /tmp/a is already closed", "File descriptor 4: already closed",
            "File descriptor already closed"},
           {"File descriptor 3 was closed already", "File descriptor 14 was closed already",
            "File descriptor was closed already"},
           {"File descriptor -1 Invalid file descriptor", "File descriptor 2000 Invalid file descriptor",
            "File descriptor Invalid file descriptor"},
           {"File descriptor 3", "File descriptor 14", "File descriptor"},
           // Sizes that follow the input, and "ulimit -c"
           {"Source and destination overlap in strncpy(0x4a, 0x4c, 5)", "Source and destination overlap in strncpy(0x5a, 0x5c, 12)",
            "Source and destination overlap in strncpy(, , N)"},
           {"Argument 'size' of function malloc has a fishy (possibly negative) value: -33",
            "Argument 'size' of function malloc has a fishy (possibly negative) value: -26",
            "Argument 'size' of function malloc has a fishy (possibly negative) value: -N"},
           {"Process terminating with default action of signal 6 (SIGABRT)",
            "Process terminating with default action of signal 6 (SIGABRT): dumping core",
            "Process terminating with default action of signal 6 (SIGABRT)"}}) {
    const std::string trace = "\n==1==    at 0x1: f (a.c:1)\n==1== \n";
    passed &= runCliTest("CLI Same " + kind, {"-k", "--json", "--unique"}, "==1== " + first + trace + "==1== " + second + trace,
                         "\"signature\":\"" + kind + "\\nf (a.c:LINE)\\n\"}\n", 0, second);
  }
  // Another build can report a copy that the compiler made of the function.
  const std::string built = "==1== Invalid read\n==1==    at 0x1: ";
  for (const auto& [frame, expected] : std::vector<std::pair<std::string, std::string>>{
           {"load.constprop.0.isra.0.cold (a.c:9)", "load (a.c:LINE)"},
           {"load.lto_priv.2608.cold.1 (in /x/app)", "load (in app)"},
           {"??? (in /builds/1/my app)", "??? (in my app)"}, {"main (in ./build/app)", "main (in app)"},
           {"main (in /builds/1 (in /tmp)/app)", "main (in app)"}, {"main (a (in /tmp)/b.c:1)", "main (a (in /tmp)/b.c:LINE)"},
           {"load.part.0", "load"},
           {"load.part.0 [clone .cold", "load [clone "}, // the line was cut
           {"load(int) [clone .constprop.0] [clone .cold] (a.cc:9)", "load(int) (a.cc:LINE)"},
           {"load(int) [clone .__uniq.2060.llvm.77] (a.cc:9)", "load(int) (a.cc:LINE)"},
           {"load.cold5 (x.part.1.c:9)", "load.cold5 (x.part.1.c:LINE)"},
           {"main (x.cold.c:9)", "main (x.cold.c:LINE)"}}) {
    passed &= runCliTest("CLI Signature Of A Copy: " + frame, {"-k", "--json"}, built + frame + "\n==1== \n",
                         "\"signature\":\"Invalid read\\n" + expected + "\\n\"}\n");
  }
  passed &= runCliTest("CLI Signature Of A Copy By LLVM", {"-k", "--json", "-d", "2"},
                       "==1==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in f(void ()) (.part.0.cold) a.cc:9\n"
                       "    #1 0x2 in run (.llvm.16487548056635071903) a.rs:3:7\n",
                       R"("signature":"SEGV\nf(void ()) a.cc:9\nrun a.rs:3:7\n"})");
  // Valgrind cannot always name an inlined function.
  const std::string nameless = built + "UnknownInlinedFun (a.c:7)\n==1==    by 0x1: ";
  const std::string outer = " (b.c:9)\n==1==    by 0x2: main (b.c:5)\n==1== \n";
  passed &= runCliTest("CLI Signature Of A Nameless Function", {"-k", "--json", "--unique"},
                       nameless + "one" + outer + nameless + "two" + outer,
                       R"("signature":"Invalid read\nUnknownInlinedFun (a.c:LINE)\ntwo (b.c:LINE)\n"})");
  // It calls every inlined lambda "operator()", so the function that holds the lambda counts too, or the name of the
  // lambda when an object runs it.
  const std::string lambda = built + "operator() (a.cpp:7)\n==1==    by 0x1: ", by = "\n==1==    by 0x2: ";
  const std::string state = "std::thread::_State_impl<std::thread::_Invoker<std::tuple<main::{lambda()#1}> > >::_M_run() (std_thread.h:255)";
  const std::string worker = "std::thread::_State_impl<std::thread::_Invoker<std::tuple<Worker> > >::_M_run()";
  const std::string invoke = "::_M_invoke(std::_Any_data const&) (std_function.h:290)" + by + "Pool::run() (a.cpp:9)";
  for (const auto& [callers, depth, expected] : std::vector<std::array<std::string, 3>>{
           {"for_each<int*, sum(int*)::<lambda(int)> > (stl_algo.h:9)" + by + "sum (a.cpp:1)" + by + "main (a.cpp:8)", "1", "sum(int*)"},
           {"for_each<int*, sum(int*)::<lambda(int)> > (stl_algo.h:9)", "1", "sum(int*)"},
           {"for_each<int *, (lambda at a.cpp:4:3)> (stl_algo.h:9)" + by + "sum (???:5)" + by + "main (???:8)", "1", "sum"},
           {"for_each<int *, (lambda at a.cpp:4:3)> (stl_algo.h:9)" + by + "sum (???:9)" + by + "main (???:1)", "1", "sum"},
           {"void std::__insertion_sort<int*, sum(int*)::{lambda(int)#1}>(int*) (stl_algo.h:1)" + by + "sum(int*) (a.cpp:9)", "1", "sum(int*)"},
           {"sum (a.cpp:6)" + by + "first(int*) (a.cpp:8)", "1", "sum"},
           {"sum (a.cpp:6)" + by + "operator() (a.cpp:21)" + by + state, "1", "sum"},
           {"operator() (a.cpp:12)" + by + "main (a.cpp:14)", "1", "main"},
           {"sum (a.cpp:9)" + by + "std::_Function_handler<void (), void (*)()>" + invoke, "1", "sum"},
           {"main (a.cpp:14)", "2", "main (a.cpp:LINE)\\nmain"},
           {"std::vector<int, std::allocator<int> > filter<int>(int*) (a.cpp:9)", "1", "std::vector<T> filter<T>(int*)"},
           // These run the lambda of a function further out.
           {"with_lock<load()::<lambda()> > (lock.h:7)" + by + "load() (a.cpp:9)", "1", "load()"},
           {"with_lock<(lambda at a.cpp:7:3)> (???:6)" + by + "load (???:9)" + by + "main (???:30)", "1", "load"},
           {"run (a.cpp:6)" + by + "invoke<load()::<lambda()> > (functional:126)" + by + "load() (a.cpp:9)", "1", "load()"},
           {"run (a.cpp:1)" + by + "load() (a.cpp:12)", "1", "load()"},
           {"run (task.h:7)" + by + "operator() (a.cpp:9)" + by + "load() (a.cpp:10)", "1", "load()"},
           {"run (task.h:7)" + by + "Pool::run() (pool.cpp:7)" + by + "main (a.cpp:30)", "1", "Pool::run()"},
           {"~Guard (a.cpp:6)" + by + "operator() (a.cpp:9)" + by + "load() (a.cpp:10)", "1", "load()"},
           {"UnknownInlinedFun (a.cpp:7)" + by + "load() (a.cpp:9)", "1", "load()"},
           {"_FUN (a.cpp:7)" + by + "load() (a.cpp:9)", "1", "load()"},
           {"__invoke (a.cpp:7)" + by + "load() (a.cpp:9)", "1", "load()"},
           {"run (a.cpp:20)" + by + "load (a.cpp:9)" + by + "main (a.cpp:30)", "1", "load"},
           {"load (a.cpp:30)" + by + "use (use.h:5)" + by + "save (a.cpp:20)" + by + "main (a.cpp:40)", "1", "load"},
           // These hold its name.
           {"__invoke_impl<void, main()::<lambda()> > (invoke.h:63)" + by + state, "1", "main::{lambda()#1}"},
           {"operator() (a.cpp:12)" + by + state, "1", "main::{lambda()#1}"},
           {"__invoke_impl<void, Worker> (invoke.h:63)" + by + worker + " (std_thread.h:211)", "1", worker},
           {"std::_Function_handler<void (), Worker>" + invoke, "1", "std::_Function_handler<void (), Worker>::_M_invoke(std::_Any_data const&)"},
           {"std::_Function_handler<void (int), submit<int>(int, int)::{lambda(int)#2}&>" + invoke, "1", "submit<T>(int, int)::{lambda(int)#2}"},
           {"std::_Function_handler<void (), main::{lambda()#1}::operator()() const::{lambda()#2}>" + invoke, "1",
            "main::{lambda()#1}::operator()() const::{lambda()#2}"},
           {"std::_Sp_counted_deleter<int*, open()::{lambda(int*)#1}, std::allocator<void>, (__gnu_cxx::_Lock_policy)2>::_M_dispose() "
            "(shared_ptr_base.h:590)" + by + "close(Files&) (a.cpp:9)", "1", "open()::{lambda(int*)#1}"},
           {"void std::move_only_function<void ()>::_S_invoke<open()::{lambda()#1}>(std::_Mofunc_base*) (mofunc_impl.h:217)" + by +
            "close(Files&) (a.cpp:9)", "1", "open()::{lambda()#1}"},
           {"call (a.cpp:6)" + by + "Slot<open()::{lambda()#1}>::impl() (a.cpp:5)" + by + "click() (a.cpp:9)", "1", "open()::{lambda()#1}"},
           {"void* std::__1::__thread_proxy<std::__1::tuple<std::__1::unique_ptr<int>, main::$_0> >(void*) (thread.h:209)", "1", "main::$_0"},
           {"void std::__1::__function::__policy_invoker<void ()>::__call_impl<main::$_0>(std::__1::__function::__policy_storage const*) "
            "(function.h:7)" + by + "Pool::run() (a.cpp:9)", "1", "main::$_0"},
           {"Slot<operator<<(std::ostream&, Item const&)::{lambda()#1}>::impl() (slot.h:12)", "1", "operator<<(std::ostream&, Item const&)::{lambda()#1}"},
           {"Slot<operator,(Item const&, int)::{lambda()#1}>::impl() (slot.h:12)", "1", "operator,(Item const&, int)::{lambda()#1}"},
           {"Slot<void load<int>(Flag<((sizeof (int))>(1))>)::{lambda()#1}>::impl() (slot.h:12)", "1", "void load<T>(Flag<T>)::{lambda()#1}"},
           {"Slot<std::enable_if<(sizeof (int))>=(4), void>::type load<int>(int*)::{lambda()#1}>::impl() (slot.h:12)", "1",
            "std::enable_if<T>::type load<T>(int*)::{lambda()#1}"},
           {"Slot<$_2>::impl() (slot.h:12)" + by + "click() (a.cpp:9)", "1", "$_2"},
           {"Slot<open()::$_12>::impl() (slot.h:12)" + by + "click() (a.cpp:9)", "1", "open()::$_12"},
           {"__invoke_impl<void, open()::<lambda()> > (invoke.h:63)" + by + "call (slot.h:6)" + by + "Slot<open()::{lambda()#1}>::impl() (slot.h:12)", "1",
            "open()::{lambda()#1}"},
           // This one runs the function around it.
           {"for_each<int*, load(int)::<lambda(int)> > (stl_algo.h:9)" + by + "load (a.cpp:9)" + by + "operator() (a.cpp:21)" + by + state, "1", "load(int)"},
           {"for_each<int*, load(int)::<lambda(int)> > (stl_algo.h:9)" + by + "load(int) (a.cpp:9)" + by + "operator() (a.cpp:21)" + by + state, "1",
            "load(int)"},
           {"for_each<int*, load()::<lambda()>::<lambda(int)> > (stl_algo.h:9)" + by + "load()::{lambda()#1}::operator()() const (a.cpp:9)", "1",
            "load()::{lambda()#1}::operator()() const"},
           {"for_each<int*, main()::<lambda()>::<lambda(int)> > (stl_algo.h:9)" + by + "main::{lambda()#1}::operator()() const (a.cpp:9)", "1",
            "main::{lambda()#1}::operator()() const"},
           {"for_each<int*, load<int>(int*) requires  sizeof (T) > 1::<lambda(int)> > (stl_algo.h:9)" + by + "load<int> (a.cpp:9)", "1",
            "load<T>(int*)"},
           // The debug information can write the types of the parameters in another way than the name of the function does.
           {"for_each<int*, app::load(const Ints&)::<lambda(int)> > (stl_algo.h:9)" + by + "app::load(std::vector<int> const&) (a.cpp:9)", "1",
            "app::load(std::vector<T> const&)"},
           {"for_each<int*, (anonymous namespace)::load(const Ints&)::<lambda(int)> > (stl_algo.h:9)" + by +
            "(anonymous namespace)::load(std::vector<int> const&) (a.cpp:9)", "1", "(anonymous namespace)::load(std::vector<T> const&)"},
           {"for_each<int*, load<int>(const Ints&)::<lambda(int)> > (stl_algo.h:9)" + by + "void load<int>(std::vector<int> const&) (a.cpp:9)",
            "1", "void load<T>(std::vector<T> const&)"},
           {"for_each<int*, load(const Ints&)::Item::check(const Ints&) const::<lambda(int)> > (stl_algo.h:9)" + by +
            "load(std::vector<int> const&)::Item::check(std::vector<int> const&) const (a.cpp:9)", "1",
            "load(std::vector<T> const&)::Item::check(std::vector<T> const&) const"},
           {"for_each<int*, load(Callback)::<lambda(int)> > (stl_algo.h:9)" + by + "load(void (*)(int)) (a.cpp:9)", "1", "load(void (*)(int))"},
           {"for_each<int*, load(int*)::Item::check(int*)::<lambda(int)> > (stl_algo.h:9)" + by + "check (a.cpp:9)" + by + "load(int*) (a.cpp:12)",
            "1", "load(int*)::Item::check(int*)"},
           {"for_each<int*, Bus::operator()(const Ints&) const::<lambda(int)> > (stl_algo.h:9)" + by + "operator() (a.cpp:9)" + by +
            "Report::operator()(std::vector<int> const&) const (a.cpp:12)", "1", "Bus::operator()(const Ints&) const"},
           {"for_each<int*, Bus::operator()<int>(const Ints&) const::<lambda(int)> > (stl_algo.h:9)" + by +
            "operator()<Bus::operator()<int>(const Ints&) const::<lambda(int)> > (a.cpp:4)" + by +
            "void Bus::operator()<int>(std::vector<int> const&) const (a.cpp:9)", "1", "void Bus::operator()<T>(std::vector<T> const&) const"},
           {"for_each<int*, (anonymous namespace)::load(int)::<lambda(int)> > (stl_algo.h:9)" + by + "load (a.cpp:9)" + by +
            "(anonymous namespace)::save(int) (a.cpp:20)", "1", "(anonymous namespace)::load(int)"},
           {"for_each<int*, app::load(int)::<lambda(int)> > (stl_algo.h:9)" + by + "load (a.cpp:9)" + by + "app::load(double) (a.cpp:20)", "1",
            "app::load(int)"},
           // Compilers join functions with the same code.
           {"__invoke_impl<void, load(int)::<lambda()> > (invoke.h:63)" + by + "call<load(int)::<lambda()> > (slot.h:7)" + by +
            "visit<save(int)::<lambda()> > (variant:1982)" + by + "save(int) (a.cpp:9)", "1", "save(int)"},
           {"__invoke_impl<void, load(int)::<lambda()> > (invoke.h:63)" + by + "call (slot.h:7)" + by + "operator() (a.cpp:21)" + by +
            "for_each<int*, save(int)::<lambda(int)> > (stl_algo.h:9)" + by + "save(int) (a.cpp:22)", "1", "load(int)"},
           // A call operator of the program can run the lambda as well.
           {"operator() (slot.h:5)" + by + "call<load(int)::<lambda()> > (slot.h:7)" + by + "Button::click() (button.cpp:9)" + by +
            "for_each<Button*, main()::<lambda(Button)> > (stl_algo.h:9)" + by + "main (a.cpp:30)", "1", "load(int)"},
           // No function holds these.
           {"with_lock<app::<lambda()> > (a.cpp:9)" + by + "load (a.cpp:20)" + by + "main (a.cpp:30)", "1", "load"},
           {"with_lock<(anonymous namespace)::<lambda()> > (a.cpp:9)" + by + "load (a.cpp:20)" + by + "main (a.cpp:30)", "1", "load"},
           // It stands behind the start of the lambda, and what calls it can be nearer.
           {"load (a.cpp:20)" + by + "save (a.cpp:6)" + by + "main (a.cpp:30)", "1", "load"},
           {"run (???:90)" + by + "load (???:12)" + by + "main (???:30)", "1", "load"},
           {"load (a.cpp:11)" + by + "save(int*) (???:8)" + by + "main (???:30)", "1", "load"},
           {"_ZNSt6thread11_State_implINS_8_InvokerISt5tupleIJZ4loadITkSt8integraliEvPT_EUlvE_EEEEE6_M_runEv (std_thread.h:255)", "1",
            "_ZNSt6thread11_State_implINS_8_InvokerISt5tupleIJZ4loadITkSt8integraliEvPT_EUlvE_EEEEE6_M_runEv"},
           {"_ZNSt17_Function_handlerIFvvEZ4loadITkSt8integraliEvPT_EUlvE_E9_M_invokeERKSt9_Any_data (std_function.h:290)" + by + "main (b.cpp:30)", "1",
            "_ZNSt17_Function_handlerIFvvEZ4loadITkSt8integraliEvPT_EUlvE_E9_M_invokeERKSt9_Any_data"},
           {"with_lock<(lambda at d (1)/a.cpp:4:3)> (???:6)" + by + "run (???:2)" + by + "load (???:5)" + by + "main (???:8)", "1", "load"}}) {
    passed &= runCliTest("CLI Signature Of A Lambda: " + callers, {"-k", "--json", "-d", depth}, lambda + callers + "\n==1== \n",
                         "\"signature\":\"Invalid read\\noperator() (a.cpp:LINE)\\n" + expected + "\\n\"}\n");
  }
  passed &= runCliTest("CLI Signature Of A Lambda That Calls The Library", {"-k", "--json"},
                       built + "std::unique_ptr<int, open()::{lambda(int*)#1}>::reset(int*) (unique_ptr.h:9)" + by +
                       "operator() (a.cpp:7)" + by + "sum(int*) (a.cpp:9)\n==1== \n",
                       R"("signature":"Invalid read\noperator() (a.cpp:LINE)\nsum(int*)\n"})");
  // An optimized build can leave nothing else of a short lambda.
  passed &= runCliTest("CLI Signature Of A Thread", {"-k", "--json"}, built + state + "\n==1== \n",
                       R"("signature":"Invalid read\nstd::thread::_State_impl<T>::_M_run() (std_thread.h:LINE)\nmain::{lambda()#1}\n"})");
  passed &= runCliTest("CLI Signature Of A Generic Lambda", {"-k", "--json"},
                       built + "operator()<int> (a.cpp:7)\n==1==    by 0x2: sum(int*) (a.cpp:9)\n==1== \n",
                       R"("signature":"Invalid read\noperator()<T> (a.cpp:LINE)\nsum(int*)\n"})");
  passed &= runCliTest("CLI Signature Of A Lambda In ASan", {"-k", "--json"},
                       "==1==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in operator() a.cc:9\n    #1 0x2 in main a.cc:12\n",
                       R"("signature":"SEGV\noperator() a.cc:9\nmain\n"})");
  passed &= runCliTest("CLI Helgrind Race By Its Other Thread", {"-k", "--include-thread", "2"}, race, "", 0, "(r.c:2)");
  passed &= runCliTest("CLI Helgrind Race Below Marker", {"-m", "CUT", "--include-thread", "2"},
                       access + "==1== \nCUT\n" + conflict, "writer (r.c:2)");
  passed &= runCliTest("CLI Helgrind Lock Order", {"-k", "-v", "--include-type", "lock order"},
                       order + "==1== \n" + race + order + "==1== \n", shown(order + order));
  // valgrind --history-level=none leaves out the other access, --read-var-info=yes names the variable.
  const std::string alone = access + note + "==1== \n";
  const std::string variable =
      access + "==1==  Location 0x10 is 0 bytes inside global var \"n\"\n==1==  declared at r.c:9\n==1== \n";
  // Another process can write to the same stream, GoogleTest for example.
  const std::string interrupted = access + "==1== \n[----------] 1 test from R\n" + conflict + note + "==1== \n";
  for (const std::string& log : {order, race, alone, lock("init (r.c:3)") + access, interrupted}) {
    for (const std::string& next : {read, race}) {
      passed &= runCliTest("CLI Helgrind Error Is One Entry", {"-k", "-p"}, log + next, "Blocks Found:    2\n");
    }
  }
  // Only the first line of a paragraph says that another one follows.
  passed &= runCliTest("CLI Helgrind Words In A Frame", {"-k", "--json"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (x: lock order \"f.c:1)\n==1== \n"
                       "==1== HEAP SUMMARY:\n", "f.c:1", 0, "HEAP SUMMARY");
  passed &= runCliTest("CLI Helgrind Lock Without Error", {"-k", "-v"}, lock("init (r.c:3)"), shown(lock("init (r.c:3)")));
  passed &= runCliTest("CLI Helgrind Rule Between Errors", {"-k", "--json"}, order + "==1== ----\n==1== \n" + race,
                       "lock order", 0, "----");
  passed &= runCliTest("CLI Helgrind Lock Order Place", {"-k", "--github-actions"}, order, "::error file=r.c,line=5,title=Thread #3");
  for (const std::string& log : {race, alone, variable}) {
    passed &= runCliTest("CLI Live Helgrind Race", {"-k", "-v"}, log, shown(log), 0, "", true, nullptr, 0);
  }
  passed &= runCliTest("CLI Live Helgrind Race With Locks", {"-k", "-v"}, lock("init (r.c:3)") + race,
                       shown(race + lock("init (r.c:3)")), 0, "", true, nullptr, 0);
  // The summary ends the last error of a run, with or without an empty line between them.
  for (const std::string& error : {access, access + "==1== \n", order}) {
    passed &= runCliTest("CLI Live Helgrind Error Above Summary", {"-k", "--json"},
                         error + "==1== ERROR SUMMARY: 1 errors from 1 contexts\n", "(r.c:", 0,
                         error == access ? "" : "SUMMARY", true, nullptr, 0);
  }
  passed &= runCliTest("CLI Helgrind Lock Above Another Error", {"-k", "--json"}, lock("init (r.c:3)") + read,
                       R"({"type":"record","raw":"==1== Invalid read)");
  passed &= runCliTest("CLI Helgrind Lock Directly Above Race", {"-k", "-v"},
                       "==1==  Lock at 0x9 was first observed\n==1==    at 0x5: init (r.c:3)\n" + race + read,
                       shown(race + "==1==  Lock at 0x9 was first observed\n==1==    at 0x5: init (r.c:3)\n==1== \n" + read));
  passed &= runCliTest("CLI Helgrind Type Of A Race Below Its Lock", {"-k", "--detailed-json"}, lock("init (r.c:3)") + race,
                       R"("errorType":"Possible data race during read of size 4)");
  // Notes name other threads, also above the marker of a file, where no block is open.
  const std::string marked = "cli_invocations_helgrind.log";
  std::ofstream(marked) << access << "==1==  Address 0x10 is on thread #1's stack\n==1== \nCUT\n" << read;
  // The headline of a sanitizer ends the open block, and the marker comes only afterwards.
  passed &= runCliTest("CLI Open Block Above Marker", {"-m", "CUT"},
                       "==1== Invalid read\n==2==ERROR: AddressSanitizer: SEGV\nCUT\n", "", 0, "Invalid read");
  passed &= runCliTest("CLI Helgrind Note Above Marker", {"-m", "CUT", "--include-thread", "3", marked}, "", "Invalid read");
  std::filesystem::remove(marked);
  // valgrind -s repeats the errors below its summary. This program can read its own text as well.
  for (const std::string& log : {order + "==1== \n", lock("init (r.c:3)") + race, alone, variable}) {
    const std::string twice =
        read + "==1== \n==1== 1 errors in context 1 of 2:\n==1== ----\n==1== \n" + log + read;
    for (const std::string& input : {twice, shown(twice)}) {
      passed &= runCliTest("CLI Helgrind Repeated Error", {"-k", "-p"}, input, "Blocks Found:    2\n");
      passed &= runCliTest("CLI Helgrind Repeated Error Excluded",
                           {"-k", "--exclude-type", "Possible data race", "--exclude-type", "Thread #"}, input,
                           "Invalid read", 0, "errors in context");
    }
  }

  const std::string locks =
      "==1== Thread #12 was created\n"
      "==2== Thread #3: lock order violated\n"
      "Successfully downloaded debug info\n"
      "==1== Lock at 0x1 was first observed\n==1==    at 0x3: first (r.c:3)\n==1== \n"
      "==2== Lock at 0x2 was first observed\n==2==    at 0x4: second (r.c:4)\n";
  passed &= runCliTest("CLI Helgrind Thread Above Marker", {"--include-thread", "12"}, locks,
                       "first (r.c:3)", 0, "second (r.c:4)");
  passed &= runCliTest("CLI Helgrind Thread Per Process", {"--include-thread", "3"}, locks,
                       "second (r.c:4)", 0, "first (r.c:3)");

  // Helgrind says where the threads of the next error come from. That is no error.
  const std::string announced =
      "==1== Thread #3 was created\n==1==    at 0x3: clone (clone.S:9)\n==1==    by 0x4: main (r.c:9)\n==1== \n"
      "==1== Thread #2 was created\n==1==    at 0x5: clone (clone.S:9)\n==1== \n" + race;
  passed &= runCliTest("CLI Helgrind Announcement in Text", {"-k", "--max-errors", "1"}, announced + read,
                       "==1== Thread #3 was created\n==1==    clone (clone.S:9)\n==1==    main (r.c:9)\n", 0, "Invalid read");
  passed &= runCliTest("CLI Helgrind Announcement in JSON", {"-k", "--json", "--max-errors", "1"}, announced,
                       "reader (r.c:1)", 0, "was created");

  passed &= runCliTest("CLI Headline Below Words Of A List", {"-k", "--detailed-json"},
                       "==1== A paragraph:\n==1==  2 errors in context 3 of 4\n" + read,
                       R"("errorType":"Invalid read of size 4")");
  const std::string longPrefix = "==07:23:59:59.999 4194304== ";
  passed &= runCliTest("CLI Repeated Error With Long Numbers", {"-k", "--json"},
                       longPrefix + "1000000 errors in context 1000 of 1000:\n" +
                       longPrefix + "Invalid read of size 4\n" + longPrefix + "   at 0x1: f (m.c:1)\n",
                       "", 0, "Invalid read");

  // Both headlines end the entry before them, although no empty line does; the third entry must not count.
  passed &= runCliTest("CLI Max Errors Block Count", {"-k", "-p", "--max-errors", "2"},
                       read + "==1== Invalid write of size 4\n==1==    at 0x2: g (m.c:2)\n" + read,
                       "Blocks Found:    2\n");
  const std::string jobsConfig = "cli_invocations_paragraphs_config.json";
  std::ofstream(jobsConfig) << R"({"jobs": 4})";
  passed &= runCliTest("CLI Mixed Processes", {"-k"}, mixed, mixedOutput, 0, "Program output");
  passed &= runCliTest("CLI Mixed Processes Parallel", {"-k", "--config", jobsConfig},
                       mixed, mixedOutput, 0, "Program output");
  passed &= runCliTest("CLI Include Thread 2 Parallel",
                       {"-k", "--config", jobsConfig, "--include-thread", "2"}, threads,
                       threadTwo, 0, "Invalid read");
  std::filesystem::remove(jobsConfig);
  return passed;
}

bool testPrimaryFrames() {
  const std::vector<std::string> annotate{"-k", "--github-actions"};
  const std::vector<std::string> csv{"-k", "--csv-output", "/dev/stdout"};
  const std::string vg = "==1== Invalid read\n==1==    at 0x1: ";
  const std::string caller = "\n==1==    by 0x9: main (u.cpp:5)\n";
  const std::string sort = "\n==1==    by 0x8: std::sort<int*>(int*, int*) (stl_algo.h:6)" + caller;
  const std::string program = "::error file=u.cpp,line=5,";
  const std::string library = "operator new(unsigned long) (vg_replace_malloc.c:487)\n"
                              "==1==    by 0x2: std::vector<int>::vector(unsigned long) (stl_vector.h:570)\n==1==    by 0x3: ";
  const std::string start = "\n==1==    by 0x6: call_init (libc-start.c:144)\n"
                            "==1==    by 0x7: __libc_start_main@@GLIBC_2.34 (libc-start.c:359)\n"
                            "==1==    by 0x8: _start (in /x/app)\n";
  const std::string thread = "\n==1==    by 0x6: start_thread (pthread_create.c:448)\n==1==    by 0x7: clone (clone.S:100)\n";
  const std::string asan = "==2==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in ";
  const std::string leaks =
      "==1== 8 bytes in 1 blocks are definitely lost in loss record 1 of 2\n"
      "==1==    at 0x1: malloc (vg_replace_malloc.c:1)\n==1==    by 0x2: leak (a.c:7)\n"
      "==1==  Block was alloc'd at\n==1==    at 0x3: first (a.c:2)\n"
      "==1== 16 bytes in 1 blocks are definitely lost in loss record 2 of 2\n"
      "==1==    at 0x1: malloc (vg_replace_malloc.c:1)\n==1==    by 0x2: leak (a.c:7)\n"
      "==1==  Block was alloc'd at\n==1==    at 0x4: second (a.c:3)\n";
  struct FrameCase {
    std::string input;
    std::vector<std::string> options;
    std::string expected;
    std::string forbidden = "";
  };
  const FrameCase cases[] = {
      {vg + "_itoa_word (_itoa.c:8)\n==1==    by 0x2: __vfprintf_internal (vfprintf-internal.c:10)\n"
            "==1==    by 0x3: printf (printf.c:4)" + caller, annotate, program},
      {vg + "printf (printf.c:4)" + caller + vg + "printf (printf.c:4)\n==1==    by 0x3: print (u.cpp:6)\n",
       {"-k", "--unique", "--github-actions"}, "::error file=u.cpp,line=6,"},
      {vg + "write (write.c:1)\n==1==    by 0x2: _IO_new_file_write (fileops.c:2)\n"
            "==1==    by 0x3: new_do_write (fileops.c:3)\n"
            "==1==    by 0x4: _IO_do_write@@GLIBC_2.2.5 (fileops.c:4)" + caller, annotate, program},
      {vg + "__fopen_internal (iofopen.c:1)\n==1==    by 0x2: fopen (iofopen.c:2)" + caller,
       csv, ",u.cpp,5,main,"},
      {vg + "__vfprintf_internal (vfprintf-internal.c:1)" + caller, annotate, program},
      {vg + "_IO_new_file_write (fileops.c:2)" + caller, annotate, program},
      {vg + "_int_free (malloc.c:1)\n==1==    by 0x2: free (in /lib/libc.so.6)" + caller, annotate, program},
      {vg + "_int_malloc (malloc.c:1)\n==1==    by 0x2: malloc (in /lib/libc.so.6)" + caller, annotate, program},
      {vg + "getdelim (in /x/app)\n==1==    by 0x2: open (open64.c:1)\n"
            "==1==    by 0x3: strlen (strlen-avx2.S:3)" + caller, annotate, program},
      {vg + "__isoc99_sscanf (sscanf.c:1)\n==1==    by 0x2: scan (sscanf.c:8)\n", csv, ",sscanf.c,8,scan,"},
      {vg + "__isoc23_strtol (in /x/app)\n==1==    by 0x2: parse (in /x/app)\n", csv, ",in /x/app,,parse,"},
      {vg + "read (src/io.c:3)" + caller, csv, ",src/io.c,3,read,"},
      {vg + "read (read.h:2)" + caller, csv, ",read.h,2,read,"},
      {vg + "send(Message const&) (in /x/app)" + caller, csv, ",in /x/app,,send(Message const&),"},
      {vg + "at (basic_string.h:2)\n==1==    by 0x2: by (order.c:7)" + caller, csv, ",order.c,7,by,"},
      {vg + "__parse (parse.c:4)\n==1==    by 0x2: parse (parse.c:9)" + caller, csv, ",parse.c,4,__parse,"},
      {vg + "step (parse.c:3)\n==1==    by 0x2: __parse (parse.c:4)" + caller, csv, ",parse.c,3,step,"},
      {vg + "step (fileops.c:2)\n==1==    by 0x2: __write_internal (fileops.c:4)\n"
            "==1==    by 0x3: fwrite (iofwrite.c:8)" + caller, annotate, program},
      {vg + "_free_node (list.c:8)" + caller, csv, ",list.c,8,_free_node,"},
      {vg + "_Z4lessii (sort.cpp:4)" + sort, csv, ",sort.cpp,4,_Z4lessii,"},
      {vg + "__compare(int) (sort.cpp:7)" + sort, csv, ",sort.cpp,7,__compare(int),"},
      {vg + "main::{lambda(int, int)#1}::operator()(int, int) const (sort.cpp:8)" + sort,
       annotate, "::error file=sort.cpp,line=8,"},
      {vg + "Less::operator()(int, int) const (less.h:6)" + sort, annotate, "::error file=less.h,line=6,"},
      {vg + "cmp (compare.c:7)\n==1==    by 0x2: qsort (in /lib/libc.so.6)" + caller, csv, ",compare.c,7,cmp,"},
      {vg + "std::ostream& std::ostream::_M_insert<long>(long) (io.cc:4)" + caller, annotate, program},
      {vg + "std::vector<int> make<int>(int) (make.cpp:3)" + caller,
       csv, ",make.cpp,3,std::vector<int> make<int>(int),"},
      {vg + "std::enable_if<(sizeof (int))<(8), int>::type f<int>(int*) (sf.cpp:4)" + caller, annotate,
       "::error file=sf.cpp,line=4,"},
      {vg + "bool std::operator< <char>(A const&, A const&) (less.cc:4)" + caller, annotate, program},
      {vg + "take(std::string const&) (app.cc:8)" + caller, csv, ",app.cc,8,take(std::string const&),"},
      {vg + "Record::operator std::string() const (record.h:9)" + caller, annotate, "::error file=record.h,line=9,"},
      {vg + "std::unique_ptr<A>::operator bool() const (ptr.cc:12)" + caller, annotate, program},
      {vg + "__gnu_cxx::__normal_iterator<int*, X>::operator*() (iter.h:4)\n"
            "==1==    by 0x2: _M_insert(int) (insert.cc:5)\n==1==    by 0x3: _S_create() (new.cc:6)" + caller,
       annotate, program},
      {vg + "??? (in /lib/libc.so.6)\n==1==    by 0x2: put (in /lib/libstdc++.so.6)\n"
            "==1==    by 0x3: print (in /lib/libc++.so.1)\n==1==    by 0x4: (below main) (init.c:8)" + caller,
       annotate, program},
      {vg + "put (in /opt/gcc/lib64/libstdc++.so.6)\n==1==    by 0x2: print (in /opt/llvm/lib/libc++.so.1)" + caller,
       annotate, program},
      {vg + "lock (hg_intercepts.c:1)\n==1==    by 0x2: unlock (drd_pthread_intercepts.c:2)" + caller,
       annotate, program},
      {asan + "strcpy asan_interceptors.cpp.o\n    #1 0x2 in copy /a.cpp:8:4\n", csv, ",/a.cpp,8,copy,"},
      {vg + "a() (/usr/include/sys/a.h:1)\n==1==    by 0x2: b() (/opt/include/c++/5/b.h:2)\n"
            "==1==    by 0x3: c() (/src/libstdc++-v3/c.cc:3)\n==1==    by 0x4: d (/usr/src/debug/glibc/d.c:4)\n"
            "==1==    by 0x5: e (/build/glibc-1/e.c:5)" + caller, annotate, program},
      {vg + "run (/usr/src/debug/myapp/src/a.c:8)" + caller, csv, ",/usr/src/debug/myapp/src/a.c,8,run,"},
      {vg + "open (fstream:850)\n==1==    by 0x2: insert (bits/vector.tcc:6)\n"
            "==1==    by 0x3: push_back (stl_vector.h:7)" + caller, annotate, program},
      {vg + "operator() (std_function.h:1)\n==1==    by 0x2: __invoke_impl<void, main()::<lambda(int)>, int> (invoke.h:2)\n"
            "==1==    by 0x3: release (shared_ptr.h:4)" + caller, annotate, program},
      {vg + "SharedPtr<int>::~SharedPtr() (shared_ptr.h:7)" + caller,
       annotate, "::error file=shared_ptr.h,line=7,"},
      {vg + "reset (shared_ptr_local.h:3)" + caller, csv, ",shared_ptr_local.h,3,reset,"},
      {vg + "compare (stl_helpers.h:1)" + sort, csv, ",stl_helpers.h,1,compare,"},
      {vg + "allocate (allocator.h:2)\n==1==    by 0x2: allocate (alloc_traits.h:3)" + caller, annotate, program},
      {vg + "find (hashtable.h:3)\n==1==    by 0x2: at (hashtable_policy.h:4)" + caller, annotate, program},
      {vg + "find (hashtable.h:3)\n==1==    by 0x2: find (unordered_map.h:4)" + caller, annotate, program},
      {vg + "find (hashtable.h:3)\n==1==    by 0x2: find (unordered_set.h:4)" + caller, annotate, program},
      {vg + "hash (functional_hash.h:3)\n==1==    by 0x2: operator() (string_view:4)" + caller, annotate, program},
      {vg + "allocate (allocator.h:2)\n==1==    by 0x2: create (hashtable.h:3)" + caller,
       csv, ",allocator.h,2,allocate,"},
      {vg + "hash (hashtable_local.h:2)" + sort, csv, ",hashtable_local.h,2,hash,"},
      {vg + "move(int) (move.h:3)" + sort, csv, ",move.h,3,move(int),"},
      {vg + "malloc (vg_replace_malloc.c:7)\n==1==    by 0x2: fopen (iofopen.c:9)\n"
            "==1==  Uninitialised value was created by a heap allocation" + caller +
            "==1==  Block was alloc'd at" + caller,
       annotate, "::error file=iofopen.c,line=9,"},
      {asan + "malloc /lib/asan/asan_malloc.cpp:5\n    #1 0x2 in write write.c:4\n"
              "freed by thread T0 here:\n    #0 0x3 in release app.c:7\n"
              "previously allocated by thread T0 here:\n    #0 0x4 in make app.c:9\n",
       csv, ",SEGV,write.c,4,write,"},
      {vg + "malloc (vg_replace_malloc.c:7)\n", csv, ",vg_replace_malloc.c,7,malloc,"},
      // What a compiler adds to the program: objects that are made before main() and removed after it.
      {vg + library + "__static_initialization_and_destruction_0() (g.cpp:2)\n"
            "==1==    by 0x4: _GLOBAL__sub_I_p (g.cpp:8)" + start, annotate, "::error file=g.cpp,line=2,"},
      {vg + library + "__static_initialization_and_destruction_0 (config.h:2)\n"
            "==1==    by 0x4: _GLOBAL__sub_I_p (g.cpp:8)" + start, annotate, "::error file=config.h,line=2,"},
      {vg + library + "__cxx_global_var_init.1 (g.cpp:4)\n"
            "==1==    by 0x4: _GLOBAL__sub_I_g.cpp (???:0)" + start, annotate, "::error file=g.cpp,line=4,"},
      {vg + library + "_GLOBAL__sub_I_p (g.cpp:8)" + start, annotate, "::error file=g.cpp,line=8,"},
      {vg + library + "__tcf_0 (g.cpp:7)\n==1==    by 0x4: __run_exit_handlers (exit.c:118)\n"
            "==1==    by 0x5: exit (exit.c:148)\n==1==    by 0x6: (below main) (libc_start_call_main.h:83)\n",
       annotate, "::error file=g.cpp,line=7,"},
      {vg + "__grid_MOD_fill (grid.f90:5)\n==1==    by 0x2: MAIN__ (main.f90:12)" + caller, csv, ",grid.f90,5,__grid_MOD_fill,"},
      // Functions of the program that the library calls.
      {vg + "_worker (race.c:8)\n==1==    by 0x2: mythread_wrapper (hg_intercepts.c:406)" + thread, csv, ",race.c,8,_worker,"},
      {vg + "use (cb.c:12)\n==1==    by 0x2: _destroy (cb.c:17)\n"
            "==1==    by 0x3: __nptl_deallocate_tsd (nptl_deallocate_tsd.c:73)" + thread, csv, ",cb.c,12,use,"},
      {vg + "_int_free (malloc.c:1)\n==1==    by 0x2: _dl_close (dl-close.c:2)\n==1==    by 0x3: _nl_load (loadlocale.c:3)\n"
            "==1==    by 0x4: _nss_files_getpwnam_r (files-pwd.c:4)\n==1==    by 0x5: _fitoa_word (_fitoa_word.c:5)\n"
            "==1==    by 0x6: puts (in /lib/libc.so.6)" + caller, annotate, program},
      {vg + "msort_with_tmp.part.0 (qsort.c:222)\n==1==    by 0x2: qsort_r (qsort.c:409)" + caller, annotate, program},
      {vg + "msort_with_tmp (msort.c:65)\n==1==    by 0x2: qsort_r (msort.c:297)" + caller, annotate, program},
      {vg + "msort_with_tmp.part.0 (qsort.c:222)\n==1==    by 0x2: __qsort_r (qsort.c:400)" + caller, annotate, program},
      {vg + "same (sort.c:4)\n==1==    by 0x2: _int_less (sort.c:7)\n==1==    by 0x3: qsort_r (qsort.c:409)" + caller,
       csv, ",sort.c,4,same,"},
      {vg + "swap (qsort.c:3)\n==1==    by 0x2: sort (qsort.c:9)" + caller, csv, ",qsort.c,3,swap,"},
      {vg + "open (msort.c:5)" + caller, csv, ",msort.c,5,open,"},
      {vg + "read (base64.c:5)" + caller, csv, ",base64.c,5,read,"},
      {vg + "_exit (_exit.c:30)" + caller, annotate, program},
      // glibc with its debug information: common functions, their variants, and files that only glibc has
      {vg + "strsep (strsep.c:33)\n==1==    by 0x2: syscall (syscall.S:38)\n==1==    by 0x3: raise (raise.c:26)\n"
            "==1==    by 0x4: pthread_sigmask (pthread_sigmask.c:43)" + caller, annotate, program},
      {vg + "fopen64 (iofopen.c:86)\n==1==    by 0x2: localtime_r (localtime.c:43)\n==1==    by 0x3: strerror_l (strerror_l.c:30)\n"
            "==1==    by 0x4: strtok_r (strtok_r.c:9)\n==1==    by 0x5: __strtol_l (strtol_l.c:4)" + caller, annotate, program},
      {vg + "internal_fnmatch (fnmatch_loop.c:9)\n==1==    by 0x2: getpwnam (getXXbyYY.c:135)\n"
            "==1==    by 0x3: process_long_option (getopt.c:5)\n==1==    by 0x4: _getopt_internal_r (getopt.c:8)\n"
            "==1==    by 0x5: getopt_long (getopt1.c:29)\n==1==    by 0x6: toupper (ctype.c:52)" + caller, annotate, program},
      {vg + "outstring_func (vfprintf-internal.c:239)\n==1==    by 0x2: fwrite_unlocked (iofwrite_u.c:42)" + caller, annotate, program},
      {vg + "vgPlain_amd64_linux_REDIR_FOR_strcmp (in /usr/lib/valgrind/memcheck-amd64-linux)" + caller, annotate, program},
      // Without a source file it is glibc's in a static program, or a function of the program itself.
      {vg + "mmap (in /x/app)\n==1==    by 0x2: map_code (map.c:3)\n", csv, ",map.c,3,map_code,"},
      {vg + "access (in /x/app)\n==1==    by 0x2: pthread_once (in /x/app)\n==1==    by 0x3: update (in /x/app)\n", csv, ",in /x/app,,update,"},
      {vg + "link (in /x/app)\n==1==    by 0x2: update (in /x/app)\n", csv, ",in /x/app,,link,"},
      {vg + "dlopen (in /usr/lib/system/libdyld.dylib)\n==1==    by 0x2: load (in /x/app)\n", csv, ",in /x/app,,load,"},
      {vg + "dlerrorSet(char const*) (in /usr/lib/dyld)\n==1==    by 0x2: load (in /x/app)\n", csv, ",in /x/app,,load,"},
      {asan + "dlerrorSet (/usr/lib/dyld:arm64e+0x1)\n    #1 0x2 in load (/x/app:arm64+0x2)\n", csv, ",load,"},
      {vg + "CFHash (in /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation)\n==1==    by 0x2: load (in /x/app)\n",
       csv, ",in /x/app,,load,"},
      {vg + "memmem (in /lib/libc.so.6)\n==1==    by 0x2: link (in /x/app)\n", csv, ",in /x/app,,link,"},
      {vg + "close (in /x/app)\n==1==    by 0x2: exit (in /lib/libc.so.6)\n==1==    by 0x3: main (in /x/app)\n", csv, ",in /x/app,,close,"},
      {vg + "std::once_flag::_Prepare_execution::_Prepare_execution<std::call_once<f()::{lambda()#1}>(std::once_flag&, f()::{lambda()#1}&&)::"
            "{lambda()#1}>(f()::{lambda()#1}&)::{lambda()#1}::_FUN() (in /x/app)\n==1==    by 0x2: f() (in /x/app)\n", csv,
       ",in /x/app,,f(),"},
      {asan + "strtok (/x/app+0x1)\n    #1 0x2 in split (/x/app+0x2)\n", csv, ",split,"},
      {asan + "operator() /a.cpp:7\n    #1 0x2 in _FUN /a.cpp:9\n    #2 0x3  (/lib/libasan.so.8+0x1)\n    #3 0x4 in load(int*) /a.cpp:6\n", csv,
       ",/a.cpp,7,operator(),"},
      {vg + "error (error.c:9)" + caller, csv, ",error.c,9,error,"},
      {vg + "time_left (time.c:3)" + caller, csv, ",time.c,3,time_left,"},
      {vg + "select (list.c:7)" + caller, csv, ",list.c,7,select,"},
      {vg + "fetch_sub (atomic_base.h:628)\n==1==    by 0x2: _ZN9__gnu_cxxL27__exchange_and_add_dispatchEPii.constprop.0 (atomicity.h:84)\n"
            "==1==    by 0x3: operator()<int*, int> (ranges_util.h:463)\n==1==    by 0x4: operator<< (chrono_io.h:8)" + caller,
       annotate, program},
      // The type of a result is not the name of the function.
      {vg + "(anonymous namespace)::Item& std::vector<Item>::emplace_back<int>(int&&) (vector.cc:3)" + caller, annotate, program},
      {vg + "f(int)::{lambda(int)#1} std::move_only<X>(X&&) const (lambda.cc:3)" + caller, annotate, program},
      {vg + "void (*std::for_each<char**, void (*)(void*)>(char**, char**, void (*)(void*)))(void*) (each.cc:3)" + caller,
       annotate, program},
      {vg + "char const (&std::forward<char const (&) [6]>(std::remove_reference<char const (&) [6]>::type&)) [6] (move.h:71)" +
       caller, annotate, program},
      {vg + "(anonymous namespace)::find(std::string const&) (find.cc:3)" + caller,
       csv, ",find.cc,3,(anonymous namespace)::find(std::string const&),"},
      {vg + "void (*pick<int>(int, std::vector<int>))(int) (pick.cc:7)" + caller, annotate, "::error file=pick.cc,line=7,"},
      {vg + "wrap(int, std::vector<int>)::{lambda()#1}::operator()() const (wrap.cc:8)" + caller,
       annotate, "::error file=wrap.cc,line=8,"},
      {vg + "decltype (&std::numeric_limits<int>::is_signed) f<int>() (f.cc:9)" + caller, annotate, "::error file=f.cc,line=9,"},
      // Libraries of the system without source lines, and programs that are installed.
      {vg + "epoll_ctl (in /usr/lib64/libc-2.28.so)" + caller, annotate, program},
      {vg + "g_malloc (in /lib/x86_64-linux-gnu/libglib-2.0.so.0)" + caller, annotate, program},
      {vg + "??? (in /x/plugin.so)" + caller, csv, ",in /x/plugin.so,,???,"},
      {asan + "start_helper (/x/app+0x9)\n    #1 0x2 in main u.cpp:5:3\n", annotate, program},
      {vg + "??? (in /lib/ld-musl-x86_64.so.1)" + caller, annotate, program},
      {vg + "epoll_ctl (in /opt/glibc/lib/libc-2.28.so)" + caller, annotate, program},
      {vg + "??? (in /opt/musl/lib/ld-musl-x86_64.so.1)" + caller, annotate, program},
      {vg + "strdup (strdup.c:42)\n==1==    by 0x2: read_name (in /usr/libexec/app)" + caller,
       csv, ",in /usr/libexec/app,,read_name,"},
      {vg + "find (in /home/u/lib/libfind.so)" + caller, csv, ",in /home/u/lib/libfind.so,,find,"},
      {asan + "g_malloc (/usr/lib/libglib-2.0.so.0+0x5e0f1)\n    #1 0x2 in main (/x/app+0x7)\n", csv, ",main,"},
      {asan + "g_free (/usr/lib/libglib-2.0.so.0+0x5e0f1)\n    #1 0x2 in _start (/x/app+0x7)\n", csv, ",g_free,"},
      {vg + "f (???:49)" + caller, csv, ",Invalid read,,,f,"},
      {vg + "f (???:49)" + caller, annotate, "::error title=Invalid read::"},
      {asan + "S<sizeof (int) / 4> f<int>() /a.cpp:5\n", csv, ",/a.cpp,5,S<sizeof (int) / 4> f<int>(),"},
      {asan + "f my dir/a file.c:3:5\n", csv, ",my dir/a file.c,3,f,"},
      {asan + "operator bool src/a.h:3:5\n", csv, ",src/a.h,3,operator bool,"},
      {asan + "thread-local initialization routine for x /a.cc:3:5\n", csv,
       ",/a.cc,3,thread-local initialization routine for x,"},
      {asan + "f(int) const src/a.cpp:3\n", csv, ",src/a.cpp,3,f(int) const,"},
      // A program without debug information below glibc's start of a thread, and a part of it in a report of GCC.
      {asan + "work (/x/app+0x9)\n    #1 0x2 in start_thread nptl/pthread_create.c:442:8\n    #2 0x3 in clone3 x86_64/clone3.S:81\n",
       csv, ",in /x/app,,work,"},
      {asan + "gomp_thread_start (/usr/lib/libgomp.so.1+0x9)\n    #1 0x2 in start_thread nptl/pthread_create.c:442:8\n"
              "    #2 0x3 in clone3 x86_64/clone3.S:81\n", csv, ",in /usr/lib/libgomp.so.1,,gomp_thread_start,"},
      {asan + "parse (/x/app+0x9)\n    #1 0x2 in main /src/main.c:12\n", csv, ",in /x/app,,parse,"},
      // Clang links the functions that it replaces into the program.
      {asan + "MemcmpInterceptorCommon(void*, int (*)(void const*)) (/x/app+0x9)\n    #1 0x2 in memcmp (/x/app+0x8)\n"
              "    #2 0x3 in same (/x/app+0x7)\n", csv, ",in /x/app,,same,"},
      {asan + "printf_common(void*, char const*) (/x/app+0x9)\n    #1 0x2 in printf (/x/app+0x8)\n"
              "    #2 0x3 in show (/x/app+0x7)\n", csv, ",in /x/app,,show,"},
      {asan + "poll (/x/app+0x9)\n    #1 0x2 in wait /a.c:9:3\n", csv, ",/a.c,9,wait,"},
      {asan + "parse (/x/libparse.so+0x9)\n    #1 0x2 in main /a.c:9:3\n", csv, ",in /x/libparse.so,,parse,"},
      {vg + "epoll_ctl (syscall-template.S:120)\n==1==    by 0x2: pipe (pipe.c:29)\n==1==    by 0x3: dup2 (dup2.c:29)\n"
            "==1==    by 0x4: setsockopt (setsockopt.c:29)\n==1==    by 0x5: gen_tempname_len (tempname.c:264)" + caller,
       annotate, program},
      // Clang without -g names the file of the program for the library code in it, but no line.
      {"==1==ERROR: LeakSanitizer: detected memory leaks\n\n"
       "Direct leak of 200 byte(s) in 1 object(s) allocated from:\n    #0 0x1 in malloc (/x/jobs+0x1)\n"
       "    #1 0x2 in load() jobs.cpp\n    #2 0x3 in void std::__invoke_impl<void, main::$_1&>(std::__invoke_other, main::$_1&) jobs.cpp\n"
       "    #3 0x4 in run(std::function<void ()> const&) (/x/jobs+0x4)\n", csv, ",jobs.cpp,,load(),"},
      {asan + "compare jobs.cpp\n    #1 0x2 in void std::__insertion_sort<int*, int (*)(int, int)>(int*, int*, int (*)(int, int)) jobs.cpp\n"
              "    #2 0x3 in main jobs.cpp\n", csv, ",jobs.cpp,,compare,"},
      {"==1==ERROR: AddressSanitizer: odr-violation (0x55):\n  [1] size=32 'a' s/m.c:1:5 in /x/two\n  [2] size=16 'a' a.c:1:5 in ./a.so\n"
       "These globals were registered at these points:\n  [1]:\n    #0 0x1 in __asan_register_globals (/x/libasan.so.8+0x1)\n"
       "    #1 0x2 in _sub_I_00099_1 (/x/two+0x2)\n", annotate, "::error file=s/m.c,line=1,title=odr-violation::"},
      // A program can add to a template of the library, and the C++ runtime has a namespace of its own.
      {vg + "operator<<(std::ostream&, Key const*) (key.cpp:6)\n"
            "==1==    by 0x2: std::less<Key*>::operator()(Key* const&, Key* const&) const (key.cpp:9)\n"
            "==1==    by 0x3: std::set<Key*>::find(Key* const&) (stl_set.h:795)" + caller, annotate, "file=key.cpp,line=6,"},
      {vg + "abort (abort.c:79)\n==1==    by 0x2: __cxxabiv1::__terminate(void (*)()) (eh_terminate.cc:48)\n"
            "==1==    by 0x3: std::terminate() (eh_terminate.cc:58)\n==1==    by 0x4: __cxa_throw (eh_throw.cc:98)" + caller,
       annotate, program},
      // Checked functions, older versions of glibc, the locks of the C++ library, and a library that is loaded.
      {vg + "memcpy (string3.h:53)" + caller, annotate, program},
      {vg + "open (open64.c:48)\n==1==    by 0x2: open (fcntl2.h:53)" + caller, annotate, program},
      {vg + "poll (poll.c:29)\n==1==    by 0x2: poll (poll2.h:39)" + caller, annotate, program},
      // Code from a pipe, and a lexer that make has built with "lex -t".
      {vg + "yylex (<stdout>:850)" + caller, csv, ",<stdout>,850,yylex,\"Invalid read\nyylex (<stdout>:LINE)\n\""},
      {asan + "count /src/<stdin>:3:5\n    #1 0x2 in main u.cpp:5:3\n", annotate, "::error file=/src/<stdin>,line=3,"},
      {vg + "_fxstat (fxstat.c:35)\n==1==    by 0x2: fstat (stat.h:469)" + caller, annotate, program},
      {vg + "basic_string (cow_string.h:640)" + caller, annotate, program},
      {vg + "tolower (ctype.h:216)" + caller, annotate, program},
      {vg + "syslog (syslog.h:37)" + caller, annotate, program},
      {vg + "syslog(int, char const*, ... pass_object_size1) (syslog.h:45)" + caller, annotate, program},
      {vg + "printf(char const*, ... pass_dynamic_object_size1) (stdio2.h:102)" + caller, annotate, program},
      // glibc has a splice() in a file of this name too, but so can a program with lists.
      {vg + "splice (splice.c:3)" + caller, annotate, "::error file=splice.c,line=3,"},
      // A program can have headers of these names too.
      {vg + "write (stat.h:1)" + caller, annotate, "::error file=stat.h,line=1,"},
      {vg + "write (ctype.h:2)" + caller, annotate, "::error file=ctype.h,line=2,"},
      {vg + "write (syslog.h:3)" + caller, annotate, "::error file=syslog.h,line=3,"},
      {vg + "swap<int> (src/move.h:2)" + caller, annotate, "::error file=src/move.h,line=2,"},
      {vg + "cleanup (w.cpp:10)\n==1==    by 0x2: ~_Impl (w.cpp:11)\n==1==    by 0x3: operator() (unique_ptr.h:93)" + caller,
       annotate, "::error file=w.cpp,line=10,"},
      {vg + "pthread_mutex_lock (hg_intercepts.c:9)\n==1==    by 0x2: __gthread_mutex_lock(pthread_mutex_t*) (gthr-default.h:748)\n"
            "==1==    by 0x3: std::mutex::lock() (std_mutex.h:103)" + caller, annotate, program},
      {vg + "_M_begin (stl_tree.h:1378)\n==1==    by 0x2: execute_native_thread_routine (thread.cc:105)\n"
            "==1==    by 0x3: start_thread (pthread_create.c:454)\n", annotate, "::error file=stl_tree.h,line=1378,"},
      {vg + "malloc (rtld-malloc.h:56)\n==1==    by 0x2: _dl_new_object (dl-object.c:92)\n"
            "==1==    by 0x3: dl_open_worker (dl-open.c:782)\n==1==    by 0x4: _dl_catch_exception (dl-catch.c:241)\n"
            "==1==    by 0x5: _dl_open (dl-open.c:905)\n==1==    by 0x6: dlopen_doit (dlopen.c:56)\n"
            "==1==    by 0x7: _dl_catch_error (dl-catch.c:260)\n==1==    by 0x8: _dlerror_run (dlerror.c:138)\n"
            "==1==    by 0x9: dlopen@@GLIBC_2.34 (dlopen.c:81)" + caller, annotate, program},
      {vg + "_mm_storeu_si128 (emmintrin.h:739)" + caller, annotate, program},
      // Functions of newer C++ versions, and those whose name holds a blank
      {vg + "operator()<int&, int&> (ranges_cmp.h:135)" + caller, annotate, program},
      {vg + "swap<int> (move.h:238)" + caller, annotate, program},
      {vg + "void std::swap<int>(int&, int&) requires (is_move_constructible_v<int>)&&(is_move_assignable_v<int>) (move.h:238)" + caller,
       annotate, program},
      {vg + "swap_sides (move.h:8)" + caller, annotate, "::error file=move.h,line=8,"},
      {vg + "_M_overflow (print.h:141)\n==1==    by 0x2: ~_File_sink (print.h:173)\n"
            "==1==    by 0x3: println<int&> (print:147)" + caller, annotate, program},
      {vg + "std::__format::__formatter_fp<char>::format<double, X>(double, X&) const::{lambda(char*, char*)#1}::"
            "operator()(char*, char*) const (format:1896)" + caller, annotate, program},
      {vg + "std::literals::string_literals::operator\"\" s[abi:cxx11](char const*, unsigned long) (basic_string.h:5044)" + caller,
       annotate, program},
      // The run time that Clang links into the program
      {asan + "__sanitizer::internal_strlen(char const*) (/x/app+0x9)\n    #1 0x2 in main u.cpp:5\n", annotate, program},
      {asan + "__asan::Free(void*) (/x/app+0x9)\n    #1 0x2 in __lsan::Scan() (/x/app+0x8)\n    #2 0x3 in main u.cpp:5\n",
       annotate, program},
      // macOS, Windows, and a report that was shortened by hand
      {asan + "abort+0x7c (libsystem_c.dylib:arm64e+0x7a4c0)\n    #1 0x2 in main+0x10 u.cpp:5\n", annotate, program},
      {asan + "read_setting (libsystem_config.so+0x119a)\n    #1 0x2 in main u.cpp:5\n", csv, ",in libsystem_config.so,,read_setting,"},
      {asan + "operator delete(void *, unsigned __int64) C:\\vc\\lib\\asan\\asan_win_delete_scalar_size_thunk.cpp:41\n"
              "    #1 0x2 in MemcmpInterceptorCommon(void *) C:\\vc\\lib\\sanitizer_common\\sanitizer_common_interceptors.inc:896\n"
              "    #2 0x3 in memcmp+0x10 (C:\\x\\clang_rt.asan_dynamic-x86_64.dll+0x18)\n    #3 0x4 in same C:\\x\\app.cpp:7\n",
       annotate, "file=C%3A\\x\\app.cpp,line=7,"},
      {"==2==ERROR: AddressSanitizer: attempting double-free on 0x1\n    #0 free\n    #1 close_all src/a.c:7\n", annotate,
       "::error file=src/a.c,line=7,"},
      // A library that is closed again, or a call of a null pointer
      {vg + "malloc (vg_replace_malloc.c:1)\n==1==    by 0x2: ???" + caller, annotate, program},
      {leaks, {"-k", "--unique", "-d", "2", "--github-actions"}, "::error file=a.c,line=7,", "loss record 2"},
      {leaks, {"-k", "--unique", "-d", "0", "--github-actions"}, "::error file=a.c,line=7,title=16 bytes"},
  };
  bool passed = true;
  size_t index = 0;
  for (const auto& row : cases) {
    passed &= runCliTest("CLI Primary Frame " + std::to_string(++index), row.options, row.input,
                         row.expected, 0, row.forbidden);
  }
  // A server waits in one of these when somebody ends it.
  std::string waiting = "pselect64_syscall (pselect.c:34)";
  for (const std::string name : {"accept4", "eventfd_read", "fgetws", "getwc", "getwchar", "pause", "ppoll", "pselect", "recvmmsg", "sendmmsg",
                                 "sigsuspend", "sigtimedwait", "sigwait", "thrd_sleep", "waitid"}) {
    waiting += "\n==1==    by 0x2: " + name + " (" + name + ".c:29)";
  }
  passed &= runCliTest("CLI Primary Frame Of A Waiting Program", annotate, vg + waiting +
                       "\n==1==    by 0x3: sleep_for<long int, std::ratio<1> > (this_thread_sleep.h:72)" + caller, program);
  // An optimized build has these parts of the C++ library in the functions of the program.
  std::string inlined = "parse_number_string (fast_float.h:1512)\n==1==    by 0x2: from_chars<double> (fast_float.h:3)\n"
                        "==1==    by 0x2: std::from_chars(char const*, char const*, double&, std::chars_format) (floating_from_chars.cc:4)";
  for (const std::string name :
       {"allocate (memory_resource.h:79)", "operator()<int, long> (uses_allocator_args.h:9)", "directory_iterator (fs_dir.h:408)",
        "copy (fs_ops.h:61)", "push_front (forward_list.h:3)", "from_bytes (locale_conv.h:3)",
        "operator<< <char, std::char_traits<char> > (quoted_string.h:3)", "make_exception_ptr<Error> (exception_ptr.h:3)",
        "throw_with_nested<Error> (nested_exception.h:3)", "runtime_error (stdexcept_except.h:3)"}) {
    inlined += "\n==1==    by 0x2: " + name;
  }
  passed &= runCliTest("CLI Primary Frame Behind Inlined Functions", annotate, vg + inlined + caller, program);
  // One row for each of them, because one function that is known makes the others of the same file known
  for (const std::string name :
       {"abs<long, std::ratio<1> > (chrono.h:3)", "ceil<Days, long> (chrono.h:3)",
        "count (chrono.h:3)", "duration<long, std::ratio<1>, void> (chrono.h:3)", "duration_cast<Days, long> (chrono.h:3)",
        "floor<Days, long> (chrono.h:3)", "operator-<long, std::ratio<1>, long, std::ratio<1> > (chrono.h:3)", "operator+= (chrono.h:3)",
        "round<Days, long> (chrono.h:3)", "time_point_cast<Days, long> (chrono.h:3)", "time_since_epoch (chrono.h:3)",
        "to_time_t (chrono.h:3)", "basic_regex (regex.h:3)", "regex_iterator (regex.h:3)", "regex_match<char const*> (regex.h:3)",
        "regex_replace<char const*> (regex.h:3)", "regex_search<char const*> (regex.h:3)", "regex_token_iterator (regex.h:3)", "~basic_regex (regex.h:3)",
        "operator| (regex_constants.h:3)", "mapped (node_handle.h:3)", "get (refwrap.h:3)", "find (include/c++/16/bits/hashtable.h:3)",
        "_ZNSt6chronossIlTkSt20three_way_comparableIlEEEvv (chrono.h:3)", "_ZNKSt6vectorIiE4sizeEv (a.h:3)", "_ZStlsIcERSoS0_ (a.h:3)",
        "_ZNOSt8expectedIiiE9transformIiEEDaOT_ (a.h:3)", "_ZN9__gnu_cxx3popEv (a.h:3)", "operator()<int> (binders.h:3)", "~_Binder (binders.h:3)",
        "std::expected<int, int>::transform<int>(int) &&::{lambda()#1}::operator()() const (a.h:3)",
        "std::expected<int, int>::transform<int>(int) const &::{lambda()#1}::operator()() const (a.h:3)",
        "_ZNHSt4lessIvEclEii (a.h:3)", "_ZN10__cxxabiv111__terminateEPFvvE (a.h:3)", "_ZNSaIcED2Ev (a.h:3)", "_ZNSbIwE4sizeEv (a.h:3)",
        "_ZNSdD1Ev (a.h:3)", "_ZNSi4readEPcl (a.h:3)", "_ZNSo5writeEPKcl (a.h:3)", "_ZNSs4sizeEv (a.h:3)",
        "for_each<int*, app::scan<int>(int*, int) requires  integral<T>::<lambda(int)> > (stl_algo.h:3774)",
        "void scan<int>(int*) requires ((sizeof (int))>(1))::{lambda(int)#1} std::for_each<int*, void scan<int>(int*) requires "
        "((sizeof (int))>(1))::{lambda(int)#1}>(int*, int*, void scan<int>(int*) requires ((sizeof (int))>(1))::{lambda(int)#1}) (a.h:3774)",
        "void scan<int>(int*) requires (sizeof (int))>=(4)::{lambda<typename $T0>($T0)#1} std::for_each<int*, void scan<int>(int*) requires "
        "(sizeof (int))>=(4)::{lambda<typename $T0>($T0)#1}>(int*, void scan<int>(int*) requires (sizeof (int))>=(4)::{lambda<typename "
        "$T0>($T0)#1}) (a.h:3775)",
        "void std::__insertion_sort<int*, void order<int>(int*) requires std::integral<int>::Less>(int*, int*, void order<int>(int*) requires "
        "std::integral<int>::Less) (a.h:1781)",
        "__insertion_sort<int*, order<int>(int*) requires  integral<T>::Less> (stl_algo.h:1781)",
        "operator std::basic_string_view<char> (basic_string.h:945)",
        "std::once_flag::_Prepare_execution::_Prepare_execution<std::call_once<f()::{lambda()#1}>(std::once_flag&, f()::{lambda()#1}&&)::"
        "{lambda()#1}>(f()::{lambda()#1}&)::{lambda()#1}::_FUN() (mutex:849)",
        "std::__atomic_base<unsigned long>::operator unsigned long() const (atomic_base.h:378)",
        "Box::operator int() const::{lambda(int)#1} std::for_each<int*, Box::operator int() const::{lambda(int)#1}>(int*, int*, "
        "Box::operator int() const::{lambda(int)#1}) (stl_algo.h:9)",
        "allocate (allocator.h:206)\n==1==    by 0x2: allocate_at_least (allocator.h:225)\n==1==    by 0x2: allocate_at_least (alloc_traits.h:680)",
        "operator _Node_iterator (hashtable.h:881)\n==1==    by 0x2: find (hashtable.h:1968)\n==1==    by 0x2: find (unordered_map.h:1032)",
        "vprint_unicode (print.h:3)", "_File (print.h:85)\n==1==    by 0x2: vprint_nonunicode (print.h:277)"}) {
    passed &= runCliTest("CLI Primary Frame Behind " + name.substr(0, name.find_first_of("<\n")), annotate, vg + name + caller, program);
  }
  // A project can have headers with these names as well, and the library calls their functions.
  for (const std::string name :
       {"print_item (print.h", "is_less (utility.h", "operator== (move.h", "~Arena (allocator.h", "compare (hashtable.h",
        "count_ms (chrono.h", "operators (chrono.h", "chrono_start (chrono.h", "regex_iterator_next (regex.h", "regex_compile (regex.h",
        "bind_text (binders.h"}) {
    passed &= runCliTest("CLI Primary Frame In The Program: " + name, annotate, vg + name + ":7)" + sort,
                         "::error file=" + name.substr(name.find('(') + 1) + ",line=7,");
  }
  for (const auto& [file, stack] : std::vector<std::pair<std::string, std::string>>{
           {"hashtable.h", "operator() (hashtable.h:7)\n==1==    by 0x2: _M_hash_code (hashtable_policy.h:1092)"},
           {"hashtable.h", "app::Hash::operator()(app::Key const&) const (hashtable.h:7)\n==1==    by 0x2: _M_hash_code (hashtable_policy.h:1092)"},
           {"hashtable.h", "operator== (hashtable.h:7)\n==1==    by 0x2: operator() (stl_function.h:378)\n==1==    by 0x2: _M_locate (hashtable.h:917)"},
           {"move.h", "Move (move.h:7)\n==1==    by 0x2: swap<app::Move> (move.h:238)"},
           {"move.h", "Move (move.h:7)\n==1==    by 0x2: std::sort<int*>(int*, int*) (???:12)"},
           {"binders.h", "operator() (binders.h:7)"},
           {"binders.h", "_Binder (binders.h:91)\n==1==    by 0x2: copy<std::_Binder<false, int (*)(int), int> > (binders.h:7)"},
           {"binders.h", "bind_text (binders.h:7)\n==1==    by 0x2: _S_call<std::_Binder<false, int (*)(int), int>&> (binders.h:210)\n"
                         "==1==    by 0x2: operator()<std::_Binder<false, int (*)(int), int>&> (binders.h:136)"},
           {"allocator.h", "construct (allocator.h:7)\n==1==    by 0x2: construct<int> (alloc_traits.h:3)"},
           {"allocator.h", "refill (allocator.h:7)\n==1==    by 0x2: allocate (allocator.h:9)\n==1==    by 0x2: allocate (alloc_traits.h:3)"},
           {"shared_ptr.h", "int app::read<int>(int*) requires std::integral<int> (shared_ptr.h:7)"},
           {"shared_ptr.h", "int app::read<int>(int*) requires sizeof (int) >= 2 && std::is_integral_v<int> (shared_ptr.h:7)"},
           {"shared_ptr.h", "_ZN3app4readITkSt8integraliEEiPT_ (shared_ptr.h:7)"},
           {"a.h", "_ZN5Stack3popEv (a.h:7)"},
           {"token.h", "operator std::string_view (token.h:7)"},
           {"token.h", "operator const std::string& (token.h:7)"},
           {"a.cpp", "std::once_flag::_Prepare_execution::_Prepare_execution<std::call_once<f()::{lambda()#1}>(std::once_flag&, f()::{lambda()#1}&&)::"
                     "{lambda()#1}>(f()::{lambda()#1}&)::{lambda()#1}::_FUN() (a.cpp:7)\n==1==    by 0x2: __pthread_once_slow (pthread_once.c:116)\n"
                     "==1==    by 0x2: call_once<f()::<lambda()> > (mutex:923)\n==1==    by 0x2: f() (a.cpp:5)"},
           {"a.cpp", "std::call_once<f(int*)::{lambda()#1}>(std::once_flag&, f(int*)::{lambda()#1}&&)::{lambda()#1}::operator()() const (a.cpp:7)\n"
                     "==1==    by 0x2: __pthread_once_slow (pthread_once.c:116)\n"
                     "==1==    by 0x2: void std::call_once<f(int*)::{lambda()#1}>(std::once_flag&, f(int*)::{lambda()#1}&&) (mutex:923)\n"
                     "==1==    by 0x2: f(int*) (a.cpp:5)"},
           {"print.h", "text (print.h:7)\n==1==    by 0x2: std::formatter<app::Item, char>::format(app::Item const&) const (print.h:16)"},
           {"print.h", "text (print.h:7)\n==1==    by 0x2: format (format:4143)\n==1==    by 0x2: vprint_nonunicode (print.h:277)"}}) {
    passed &= runCliTest("CLI Primary Frame In The Program: " + stack, annotate, vg + stack + caller, "::error file=" + file + ",line=7,");
  }
  // Rust: the library in the forms of old and new compilers, then functions of the program that look like it
  const std::string rust = "\n==1==    by 0x9: app::main (u.cpp:5)\n==1==    by 0xA: std::rt::lang_start::<()>::{closure#0} (rt.rs:206)\n";
  std::vector<std::string> ofRust{
          "hashbrown::map::insert (/x/registry/src/hashbrown-0.14.5/src/map.rs:3)",
          "find (src/raw.rs:3)\n==1==    by 0x2: <hashbrown::map::HashMap<u8, u8>>::get (src/map.rs:7)", "core::fmt::write (mod.rs:3)",
          "hashbrown::raw::RawTableInner::fallible_with_capacity (in /x/app)", "<alloc::raw_vec::RawVecInner>::try_allocate_in (in /x/app)",
          "<&str as <alloc::ffi::c_str::CString>::new::SpecNewImpl>::spec_new_impl (in /x/app)", "<&mut [app::Item]>::sort (mod.rs:3)",
          "<T as alloc::slice::hack::ConvertVec>::to_vec (slice.rs:3)",
          "<alloc::boxed::Box<dyn app::Job> as core::ops::drop::Drop>::drop (in /x/app)",
          "<&alloc::vec::Vec<u8> as core::iter::traits::collect::IntoIterator>::into_iter (mod.rs:3)",
          "<alloc::vec::Vec<app::Item> as core::iter::traits::collect::Extend<&app::Item>>::extend (mod.rs:3)",
          "<fn() -> usize as core::ops::function::FnOnce<()>>::call_once (function.rs:250)", "alloc_zeroed (alloc.rs:93)",
          "aligned_malloc (unix.rs:14)", "new<[u8; 40]> (boxed.rs:370)", "UnknownInlinedFun (rc.rs:3)", "push_str (string.rs:3)",
          "max_by<u8> (cmp.rs:3)", "lt (cmp.rs:3)\n==1==    by 0x2: max_by<u8> (cmp.rs:7)",
          "write (sip.rs:3)\n==1==    by 0x2: write (random.rs:3)\n==1==    by 0x3: hash<u8> (mod.rs:3)",
          "UnknownInlinedFun (src/map.rs:3)\n==1==    by 0x2: extend<u8> (library/std/src/collections/hash/map.rs:3)"
          "\n==1==    by 0x3: app::args (main.rs:5)",
          "cached (grisu.rs:3)\n==1==    by 0x2: core::num::flt2dec::strategy::grisu::format_exact (grisu.rs:7)",
          "statx (weak.rs:3)\n==1==    by 0x2: std::sys::unix::fs::try_statx (fs.rs:3)", "clone (os_str.rs:3)", "add (internal_macros.rs:3)",
          "<alloc::boxed::Box<dyn core::error::Error> as core::convert::From<app::Error>>::from (in /x/app)",
          "test::test_main (library/test/src/lib.rs:3)", "rust_oom (alloc.rs:3)", "__rust_alloc (pool.rs:3)",
          "do_alloc<alloc::alloc::Global> (src/alloc.rs:3)",
          "drop_in_place<u8> (mod.rs:3)\n==1==    by 0x2: drop_in_place<app::Item> (mod.rs:7)",
          "UnknownInlinedFun (mod.rs:3)\n==1==    by 0x2: drop_in_place<app::Item> (mod.rs:3)",
          "find_inner (mod.rs:3)\n==1==    by 0x2: find<(app::Key, u8), alloc::alloc::Global> (mod.rs:7)",
          "{closure#0}<app::Item> (iter.rs:3)\n==1==    by 0x2: fold<app::Item> (iter.rs:7)",
          "next (mod.rs:3)\n==1==    by 0x2: fold<core::ops::range::Range<u8>, Output=core::fmt::Error> (iterator.rs:3)",
          "drop<u8> (mod.rs:3)\n==1==    by 0x2: drop_in_place<alloc::vec::Vec<u8>> (mod.rs:7)",
          "clone (string.rs:3)\n==1==    by 0x2: to_vec<(alloc::string::String, app::Key)> (slice.rs:3)",
          "next (iter.rs:3)\n==1==    by 0x2: next<char, core::str::iter::Chars, app::run::{closure_env#0}> (map.rs:3)",
          // A compiled library has folders with older compilers too, and link-time optimization puts it into the program.
          "<std::io::stdio::Stdout as std::io::Write>::write_all (library/std/src/io/stdio.rs:3)\n==1==    by 0x2: write_fmt<u8> (mod.rs:3)"
          "\n==1==    by 0x3: app::args (main.rs:5)",
          "std::thread::local::LocalKey<T>::with (library/std/src/thread/local.rs:3)\n==1==    by 0x2: with<u8> (mod.rs:3)"
          "\n==1==    by 0x3: app::args (main.rs:5)",
          "to_vec<u8> (slice.rs:3)\n==1==    by 0x2: args_os (library/std/src/env.rs:3)\n==1==    by 0x3: app::args (main.rs:5)",
          "take<u8> (iter.rs:3)\n==1==    by 0x2: core::str::<impl str>::trim (library/core/src/str/mod.rs:3)"
          "\n==1==    by 0x3: app::args (main.rs:5)",
          "probe (src/raw.rs:3)\n==1==    by 0x2: lookup<u8> (src/map.rs:3)"
          "\n==1==    by 0x3: get<u8> (/rustc/0123/library/std/src/collections/hash/map.rs:3)"};
  for (const std::string folder :
       {"library/alloc/src/", "library/core/src/", "/usr/src/rustc-1.85.0/library/std/src/", "/rust/deps/addr2line-0.24.2/src/",
        "/usr/src/rustc-1.41.0/src/liballoc/", "/usr/src/rustc-1.41.0/src/libcore/", "/usr/src/rustc-1.41.0/src/libstd/",
        "/rustc/0123456789abcdef0123456789abcdef01234567/library/test/src/"}) {
    ofRust.push_back("get (" + folder + "lib.rs:3)");
  }
  for (const auto& name : ofRust) {
    passed &= runCliTest("CLI Primary Frame Behind Rust's " + name, annotate, vg + name + rust,
                         name.contains("app::args") ? "::error file=main.rs,line=5," : program);
  }
  for (const auto& name : std::vector<std::string>{
          "<app::Parser>::new (lib.rs:7)", "<app::Error as std::fmt::Display>::fmt (lib.rs:7)",
          "<&app::Number as core::ops::bit::Shl<usize>>::shl (lib.rs:7)",
          "<&mut app::Number as core::ops::arith::AddAssign>::add_assign (lib.rs:7)", "<dyn app::Job>::run (lib.rs:7)",
          "<&'a app::List<T> as core::iter::traits::collect::IntoIterator>::into_iter (lib.rs:7)", "<fn(u8) -> u8 as app::Run>::run (lib.rs:7)",
          "<alloc::vec::Vec<u8> as app::Encode>::encode (lib.rs:7)",
          "<alloc::string::String as core::convert::From<app::Token>>::from (lib.rs:7)", "app::run (library/alloc/src/macros.rs:7)",
          "<alloc::vec::Vec<app::ItemList> as core::convert::From<app::Item>>::from (lib.rs:7)",
          "<alloc::vec::Vec<my_app::Item> as core::convert::From<app::Item>>::from (lib.rs:7)",
          "<alloc::vec::Vec<app::Call<fn() -> u8>> as core::convert::From<app::Call<fn() -> u8, u32>>>::from (lib.rs:7)",
          "<&(dyn app::Job + core::marker::Send) as core::fmt::Debug>::fmt (lib.rs:7)",
          "app::<impl app::ReadExt for std::fs::File>::read_packet (ext.rs:7)", "app::run (my-library/test/src/lib.rs:7)",
          "copy_from_slice<u8> (mod.rs:3)\n==1==    by 0x2: app::a::b (mod.rs:7)",
          "alloc (alloc.rs:3)\n==1==    by 0x2: app::alloc::page (alloc.rs:7)", "my_buffer_alloc (alloc.rs:7)",
          "dealloc (pool.rs:7)\n==1==    by 0x2: __rust_dealloc (pool.rs:3)", "dealloc (mem.rs:7)\n==1==    by 0x2: __rust_dealloc (main.rs:3)",
          "compare (mod.rs:7)\n==1==    by 0x2: qsort_r (in /usr/lib64/libc.so.6)",
          // the library calls a function of the program
          "drop (buffer.rs:7)\n==1==    by 0x2: drop_in_place<app::buffer::Buffer> (mod.rs:3)",
          "UnknownInlinedFun (mod.rs:7)\n==1==    by 0x2: core::ptr::drop_in_place<app::cache::Page> (mod.rs:3)",
          "next (mod.rs:7)\n==1==    by 0x2: fold<app::cache::Steps, u32> (iterator.rs:3)",
          "drop (buffer.rs:7)\n==1==    by 0x2: drop_in_place<core::option::Option<app::buffer::Buffer>> (mod.rs:3)",
          "cmp (mod.rs:7)\n==1==    by 0x2: call_once<fn()> (function.rs:3)", "read (buffer.rs:7)\n==1==    by 0x2: read<app::Source> (mod.rs:3)",
          "write (buffer.rs:7)\n==1==    by 0x2: write_all<app::Source> (mod.rs:3)",
          "poll (sync.rs:7)\n==1==    by 0x2: poll<app::sync::Later, alloc::alloc::Global> (boxed.rs:3)",
          "{async_fn#0} (mod.rs:7)\n==1==    by 0x2: poll<app::cache::load::{async_fn_env#0}, alloc::alloc::Global> (boxed.rs:3)",
          "{closure#0}<u8> (src/map.rs:7)\n==1==    by 0x2: map<u8, u8> (/rustc/0123/library/core/src/option.rs:3)",
          // a compiler that writes the folder of the library
          "send<u8> (sync.rs:7)\n==1==    by 0x2: app::run (main.rs:3)\n"
          "==1==    by 0x3: call_once<app::main::{closure#0}> (library/core/src/ops/function.rs:3)",
          "send<u8> (sync.rs:7)\n==1==    by 0x2: app::run (main.rs:3)\n==1==  Address 0x5 is 0 bytes after a block of size 4 alloc'd\n"
          "==1==    at 0x3: new<[u32; 4]> (library/alloc/src/boxed.rs:3)\n==1==    by 0x4: cell (main.rs:3)",
          "send<u8> (sync.rs:7)\n==1==    by 0x2: app::run (main.rs:3)\n"
          "==1==    by 0x3: std::rt::lang_start::<()>::{closure#0} (library/std/src/rt.rs:3)",
          "core::engine::read (crates/core/src/engine.rs:7)", "next (my-library/core/src/lib.rs:7)", "run (/x/rustc/0123456789/src/lib.rs:7)",
          "app::sync::send::<u32> (sync.rs:7)", "send<alloc::string::String> (unix.rs:7)",
          "send<alloc::vec::Vec<u8, alloc::alloc::Global>> (net.rs:7)", "parse (alloc.rs:7)", "wasm_new (boxed.rs:7)",
          "new<app::Item> (mod.rs:7)", "app::sys::less (mod.rs:7)\n==1==    by 0x2: core::slice::sort::merge (mod.rs:3)",
          "scan<u8> (map.rs:7)\n==1==    by 0x2: app::map::run (map.rs:3)", "scan<u8> (src/map.rs:7)", "push (buffer.rs:7)",
          "{closure#0} (iter.rs:7)\n==1==    by 0x2: map<u8, u8, app::iter::run::{closure_env#0}> (option.rs:3)",
          "next (walk.rs:7)\n==1==    by 0x2: from_iter<u8> (spec_from_iter.rs:3)", "core::run (engine.cpp:7)",
          "core::Engine::run(int*) (/rustc/engine.cpp:7)"}) {
    const auto place = name.substr(0, name.find(":7)"));
    passed &= runCliTest("CLI Primary Frame In A Rust Program: " + name, annotate, vg + name + rust,
                         "::error file=" + place.substr(place.rfind('(') + 1) + ",line=7,");
  }
  passed &= runCliTest("CLI Primary Frame In A C++ Namespace", csv, vg + "core::Engine::run() (in /x/app)" + caller, ",core::Engine::run(),");
  return passed;
}

// A terminal gets colours unless --color=never is given; the other rows of this file show that a pipe gets none.
// Of the lines of -p it shows only the last one, unless another text comes in between.
bool testTerminal() {
  const std::string rest = "r_a_folder_with_a_name_that_is_so.log"; // begins behind a letter of two bytes
  const std::string names[] = {"cli_invocations_terminal_shows_a_name.log", "cli_invocü" + rest}; // 41 and 48 bytes
  const std::string output = "cli_invocations_terminal.out";
  const auto last = [](const std::string& name) { return "\rProcessing " + name + ": 100% (1/1 MB)\r\n"; };
  const std::string error = "==1== Invalid read of size 4\n==1==    at 0x1: main (m.c:3)\n";
  const std::string notice = "--1-- WARNING: unhandled amd64-linux syscall: 1000";
  const struct {
    std::vector<const char*> options;
    bool redirected;       // only the messages go to the terminal
    std::string log;       // behind the first megabyte
    std::string next = ""; // what the terminal shows behind the first report of -p
    bool isLong = false;   // the name is too long for a report that the next one covers
  } rows[] = {
      {{"--keep-debug-info"}, false, error},
      {{"--color=never"}, false, error},
      {{"--color=auto", "-o", output.c_str()}, false, error},
      {{"--color=auto"}, true, error},
      {{"-p"}, false, error, "\r\n\033["},
      {{"-p"}, true, error, last(names[0])},
      {{"-p"}, true, error, last(names[1]), true},
      {{"-p"}, false, notice + '\n' + error, "\r\n" + notice + "\r\n\033["},
      {{"-p"}, true, notice + '\n' + error, "\r\n" + notice + "\r\n" + last(names[0])},
      {{"-p"}, true, "WARNING: ThreadSanitizer: data race (pid=1)\n", "\r\nWarning: Reports of ThreadSanitizer"},
      {{"-p"}, true, "==1== FATAL: unknown tool suppression type\n", "\r\n==1== FATAL: unknown"},
      {{"-p", "--context=2"}, true, error, "\r\nWarning: No source context: m.c"},
      {{"-p", "--context=2"}, true, "==1== Invalid free()\n==1==    at 0x1: main (/etc/passwd:1)\n",
       "\r\nWarning: Skipping source context outside"},
      // The summary is no error, so there is no record of it.
      {{"-p", "--json"}, false, "==1== HEAP SUMMARY:\n==1==     in use at exit: 0 bytes in 0 blocks\n", last(names[0])},
  };
  bool passed = true;
  std::string uncolored;
  for (const auto& [options, redirected, log, next, isLong] : rows) {
    const std::string& file = names[isLong];
    const std::string option = options.front();
    std::ofstream(file) << std::string(1'000'000, 'x') << '\n' << std::string(100'000, 'x') << '\n' << log;
    const int terminal = posix_openpt(O_RDWR | O_NOCTTY);
    const bool ready = terminal != -1 && grantpt(terminal) == 0 && unlockpt(terminal) == 0;
    const int screen = ready ? open(ptsname(terminal), O_RDWR | O_NOCTTY) : -1;
    if (screen == -1) {
      std::cout << "SKIP: CLI Terminal (no pseudo-terminal)\n";
      break;
    }
    const pid_t pid = fork();
    if (pid == 0) {
      dup2(screen, redirected ? STDERR_FILENO : STDOUT_FILENO);
      if (!next.empty()) dup2(screen, STDERR_FILENO);
      if (redirected && !std::freopen(output.c_str(), "w", stdout)) _exit(EXIT_COMMAND_NOT_FOUND);
      std::vector<const char*> cArgs = options;
      cArgs.insert(cArgs.begin(), programPath.c_str());
      cArgs.insert(cArgs.end(), {file.c_str(), nullptr});
      alarm(60);
      execv(cArgs[0], const_cast<char* const*>(cArgs.data()));
      _exit(EXIT_COMMAND_NOT_FOUND);
    }
    close(screen);
    std::string shown;
    char buffer[READ_BUFFER_SIZE];
    for (ssize_t count; (count = read(terminal, buffer, sizeof(buffer))) > 0;) { // ends when the program has ended
      shown.append(buffer, static_cast<size_t>(count));
    }
    close(terminal);
    int status = 1;
    waitpid(pid, &status, 0);
    if (!next.empty()) {
      const std::string first = "\rProcessing " + (isLong ? "..." + rest : file) + ": 99% (1/1 MB)";
      if (status == 0 && shown.contains(first + next) && shown.contains(last(file))) {
        TEST_PASS("CLI Terminal Progress");
      } else {
        std::cerr << "FAIL: CLI Terminal Progress ended with " << status << " for " << log << shown;
        passed = false;
      }
      continue;
    }
    if (redirected || options.back() == output) shown = read_file_to_string(output);
    if (status == 0 && shown.contains("Invalid read") && shown.contains("\033[") == (option == "--keep-debug-info")) {
      TEST_PASS("CLI Terminal Colors " + option);
    } else {
      std::cerr << "FAIL: CLI Terminal Colors " << option << " ended with " << status << "\n" << shown;
      passed = false;
    }
    if (option == "--color=never")
      passed &= expect_text("CLI Terminal Text With and Without Colors", uncolored, shown);
    else if (!redirected)
      uncolored = std::regex_replace(shown, std::regex("\033\\[[0-9;]*m"), "");
  }
  if (!uncolored.empty()) { // the other side of a new terminal is a terminal too, one on which nobody types
    const std::string program = std::exchange(programPath, "/bin/sh");
    passed &= runCliTest("CLI Terminal Input", {"-c", "rm " + output + "; exec \"$0\" --stats-json " + output + " > " + names[0] + " < /dev/ptmx", program}, "",
                         "Reading the log from the terminal", 130, "Nothing to read", true, nullptr, SIGTERM,
                         [] { poll(nullptr, 0, 50); }); // the signal has to come while the program waits for input
    // The option takes the log for its output.
    const std::string stats = "echo kept > " + output + " && exec \"$0\" --stats-json " + output;
    passed &= runCliTest("CLI Terminal Input Without A Log", {"-c", stats + " < /dev/ptmx", program}, "", "No log is named", 1);
    passed &= expect_text("CLI Terminal Input Without A Log", read_file_to_string(output), "kept\n");
    passed &= runCliTest("CLI Terminal Input By Name", {"-c", stats + " - < /dev/ptmx", program}, "",
                         "Reading the log from the terminal", 130, "", true, nullptr, SIGTERM, [] { poll(nullptr, 0, 50); });
    passed &= runCliTest("CLI Terminal Input And A Settings File",
                         {"-c", "\"$0\" --dump-config " + output + " < /dev/ptmx && grep -c depth " + output, program}, "", "1");
    programPath = program;
  }
  std::filesystem::remove(output);
  for (const auto& name : names) std::filesystem::remove(name);
  return passed;
}

// The banner, the summaries and the repetition by "valgrind -s" are text of the tool, not errors.
bool testOnlyErrorsCount() {
  const std::string head =
      "==1== Memcheck, a memory error detector\n"
      "==1== Command: ./a\n"
      "==1== \n";
  const std::string errors =
      "==1== realloc() with size 0\n"
      "==1==    at 0x1: ???\n"
      "==1== \n"
      "==1== Thread 2:\n"
      "==1== Invalid write of size 4\n"
      "==1==    at 0x2: g (a.c:2)\n"
      "==1== \n";
  const std::string tail =
      "==1== HEAP SUMMARY:\n"
      "==1==     in use at exit: 0 bytes in 0 blocks\n"
      "==1== \n"
      "==1== Use --track-origins=yes to see where uninitialised values come from\n"
      "==1== ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)\n";
  const std::string again =
      "==1== \n"
      "==1== 1 errors in context 1 of 2:\n"
      "==1== Thread 1:\n"
      "==1== realloc() with size 0\n"
      "==1==    at 0x1: ???\n"
      "==1== \n"
      "==1== 1 errors in context 2 of 2:\n"
      "==1== Thread 2:\n"
      "==1== Invalid write of size 4\n"
      "==1==    at 0x2: g (a.c:2)\n"
      "==1== \n"
      "==1== ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)\n";
  const std::string clean = head + tail;
  const std::string full = head + errors + tail + again;
  const std::string jobs = "cli_invocations_four_jobs.json";
  std::ofstream(jobs) << R"({"jobs":4})";

  bool passed = true;
  const auto expect = [&](bool condition, const std::string& what, const std::string& output) {
    if (!condition) std::cerr << "FAIL: " << what << ":\n" << output << "\n";
    passed &= condition;
  };
  for (const std::vector<std::string>& mode : {std::vector<std::string>{"-k"}, {"-k", "--config", jobs}}) {
    const auto run = [&](const std::string& log, std::vector<std::string> args, const std::string& expected) {
      std::string output;
      args.insert(args.begin(), mode.begin(), mode.end());
      passed &= runCliTest("CLI Only Errors Count", args, log, expected, 0, "", true, &output);
      return output;
    };
    const std::string plain = run(errors, {"--json"}, "realloc() with size 0");
    expect(std::count(plain.begin(), plain.end(), '\n') == 2, "Two errors", plain);
    expect(run(full, {"--json"}, "") == plain, "The same entries with banner and valgrind -s", plain);
    expect(run(clean, {"--json"}, "").empty(), "No entry for a clean run", clean);
    run(clean, {"--json-array"}, "[]");
    run(clean, {"-p"}, "Blocks Found:    0\n");
    run(full, {"-p"}, "Blocks Found:    2\n");
    for (const std::string option : {"--csv-output", "--yaml-output", "--html-report", "--markdown-report"}) {
      const std::string file = "cli_invocations_only_errors" + option;
      for (const auto& log : {clean, full}) {
        run(log, {option, file}, "HEAP SUMMARY");
        const std::string report = read_file_to_string(file);
        expect(report.contains("Invalid write") == (log == full) && !report.contains("Memcheck") &&
                   !report.contains("SUMMARY") && !report.contains("in context"), option, report);
      }
      std::filesystem::remove(file);
    }
  }
  std::filesystem::remove(jobs);

  const std::string command = "==1== Command: ./a --format : x --base 0x20 --by : y\n";
  passed &= runCliTest("CLI Banner Command Line", {"-k"}, command, command);
  passed &= runCliTest("CLI Banner Without Color", {"-k", "--color=always"}, clean, "in use at exit", 0, "\033[");
  passed &= runCliTest("CLI Banner Without Annotation", {"-k", "--github-actions"}, clean, "in use at exit", 0,
                       "::error");
  passed &= runCliTest("CLI Banner Below Marker", {},
                       "==1== Before\n==1== \nSuccessfully downloaded debug info\n" + clean, "Memcheck", 0, "Before");
  passed &= runCliTest("CLI Banner Has No Severity", {"-k", "--min-severity", "Low"}, clean, "", 0, "==1==");
  passed &= runCliTest("CLI Repetition Has No Severity", {"-k", "--min-severity", "High"}, full,
                       "realloc() with size 0\n==1==    ???\n", 0, "in context");
  passed &= runCliTest("CLI Repetition Of An Excluded Thread", {"-k", "--exclude-thread", "1"}, full,
                       "1 errors in context 2 of 2:", 0, "realloc()");
  passed &= runCliTest("CLI Repetition Of An Included Thread", {"-k", "--include-thread", "2"}, full,
                       "1 errors in context 2 of 2:", 0, "realloc()");
  passed &= runCliTest("CLI List With A Suppressed Error", {"-k", "--json-array"},
                       clean + "==1== \n==1== 1 errors (suppressed by mine) in context 1 of 1:\n==1== Invalid write of size 4\n"
                               "==1==    at 0x2: g (a.c:2)\n==1== \n",
                       "[]", 0, "Invalid write");
  passed &= runCliTest("CLI Open File Named Like A List", {"-k", "--json-array"},
                       "==1== Open file descriptor 3: report in context dev.txt\n==1==    at 0x1: f (a.c:1)\n==1== \n",
                       "Open file descriptor");
  const std::string rules = "cli_invocations_repetition.supp";
  std::ofstream(rules) << "{\n  second\n  Memcheck:Addr4\n  fun:g\n}\n";
  for (const auto& [option, value] : {std::pair{"--exclude-type", std::string("Invalid write")},
                                      {"--exclude-type-rx", "^Invalid (read|write) of size .$"},
                                      {"--suppressions", std::filesystem::absolute(rules).string()}}) {
    for (const auto& log : {full, std::regex_replace(full, std::regex("\n"), "\r\n")}) {
      passed &= runCliTest(std::string("CLI Repetition Of A Hidden Error ") + option, {"-k", option, value}, log,
                           "1 errors in context 1 of 2:", 0, "Invalid write");
    }
  }
  passed &= runCliTest("CLI Repetitions Excluded", {"-k", "--exclude-type", "errors in context"}, full, "HEAP SUMMARY", 0,
                       "in context");
  std::filesystem::remove(rules);
  passed &= runCliTest("CLI Banner Is No Error For Max Errors", {"-k", "--max-errors", "1"}, full,
                       "realloc() with size 0", 0, "Invalid write");
  passed &= runCliTest("CLI Held Banner Is No Error For Max Errors", {"--max-errors", "1"}, full,
                       "realloc() with size 0", 0, "Invalid write");
  passed &= runCliTest("CLI Strict Accepts Banner And Summaries", {"-k", "--strict"}, full, "HEAP SUMMARY");
  const std::string baseline = "cli_invocations_baseline.log";
  const std::string current = "cli_invocations_current.log";
  std::ofstream(baseline) << errors;
  std::ofstream(current) << full;
  passed &= runCliTest("CLI Diff Compares Only Errors", {"-k", "--diff", baseline, current}, "",
                       "Baseline: 2 errors\nTarget:   2 errors\n-------------------\nNew Errors: 0\nFixed Errors: 0\n");
  std::filesystem::remove(baseline);
  std::filesystem::remove(current);
  return passed;
}

bool testJsonNesting() {
  for (const std::string pattern : {"{", "[", "{[", "[{"}) {
    for (const size_t depth : {64u, 65u}) {
      std::string prefix;
      std::string suffix;
      for (size_t i = 0; i + 1 < depth; ++i) {
        const bool object = pattern[i % pattern.size()] == '{';
        prefix += object ? R"({"value":)" : "[";
        suffix += object ? '}' : ']';
      }
      std::reverse(suffix.begin(), suffix.end());
      const bool objectLeaf = pattern[(depth - 1) % pattern.size()] == '{';
      for (const char* leaf : {objectLeaf ? R"({"value":0})" : "[0]", objectLeaf ? "{}" : "[]"}) {
        const auto parsed = json::Parser::parse(prefix + leaf + suffix);
        TEST_ASSERT(parsed.has_value() == (depth == 64),
                    "JSON depth " << depth << " with container pattern " << pattern << " and leaf " << leaf);
      }
    }
  }

  const std::string brackets = std::string(65, '{') + std::string(65, '[') + R"(\"}])";
  TEST_ASSERT(json::Parser::parse(std::string(64, '[') + '"' + brackets + '"' + std::string(64, ']')),
              "Brackets inside a string at depth 64");

  std::string siblings = "[{}";
  for (size_t i = 1; i < 1024; ++i) siblings += ",{}";
  siblings += ']';
  const auto wide = json::Parser::parse(siblings);
  TEST_ASSERT(wide && wide->isArray() && wide->arrayVal.size() == 1024, "JSON array with 1024 siblings");
  TEST_PASS("JSON nesting limit");
  return true;
}

bool testUnicodeReports() {
  std::string controls = "\x7f";
  std::string escapedControls = R"(\u007f)";
  constexpr char hex[] = "0123456789abcdef";
  for (unsigned int byte = 0x80; byte <= 0x9f; ++byte) {
    controls += '\xc2';
    controls += static_cast<char>(byte);
    escapedControls += R"(\u00)";
    escapedControls += hex[byte >> 4];
    escapedControls += hex[byte & 0x0f];
  }
  const std::string ordinary = "~\u00a0\u07ff\u0800\u2027\u202a\ufffd\U00010000\U0010ffff";
  struct UnicodeCase {
    const char* name;
    std::string input;
    std::string escaped;
    std::string decoded;
  };
  const UnicodeCase cases[] = {
      {"DEL and C1 controls", controls, escapedControls, controls},
      {"Separators and noncharacters", "\u2028\u2029\ufffe\uffff", R"(\u2028\u2029\ufffe\uffff)",
       "\u2028\u2029\ufffe\uffff"},
      {"Ordinary UTF-8 and boundaries", ordinary, ordinary, ordinary},
      {"Malformed UTF-8", "\xc0\xaf\xe2\xc3\xa9\xef\x80", "\\ufffd\\ufffd\\ufffd\u00e9\\ufffd\\ufffd",
       "\ufffd\ufffd\ufffd\u00e9\ufffd\ufffd"},
      {"Quotes and backslashes", "\"\\", R"(\"\\)", "\"\\"},
  };

  const std::string yamlPath = "cli_invocations_unicode.yaml";
  const std::string statsPath = "cli_invocations_unicode_stats.json";
  for (const auto& row : cases) {
    const std::string name = std::string("CLI Unicode Reports (") + row.name + ")";
    const std::string input = "==1== Invalid read " + row.input +
                              "\n==1==    at 0x1: f" + row.input + " (x" + row.input + ".cc:3)\n";
    std::string output;
    const bool ran = runCliTest(name,
                                {"-k", "--detailed-json", "--yaml-output", yamlPath, "--stats-json", statsPath},
                                input, "\"errorType\"", 0, "", true, &output);
    const std::string yaml = read_file_to_string(yamlPath);
    const auto stats = json::Parser::parse(read_file_to_string(statsPath));
    std::filesystem::remove(yamlPath);
    std::filesystem::remove(statsPath);
    if (!ran) return false;

    const auto record = json::Parser::parse(output);
    TEST_ASSERT(record && record->isObject() && record->objectVal.contains("frames"),
                name << " missing JSON frames");
    const auto& frames = record->objectVal.at("frames").arrayVal;
    TEST_ASSERT(frames.size() == 1 && frames.front().isObject(), name << " expected one JSON frame");

    const std::string type = "Invalid read " + row.decoded;
    struct Field {
      std::string_view yamlPrefix;
      const json::ObjectMap& object;
      const char* key;
      std::string escaped;
      std::string decoded;
    };
    const Field fields[] = {
        {"- type: ", record->objectVal, "errorType", "Invalid read " + row.escaped, type},
        {"    - function: ", frames.front().objectVal, "function", "f" + row.escaped, "f" + row.decoded},
        {"      location: ", frames.front().objectVal, "location", "x" + row.escaped + ".cc:3",
         "x" + row.decoded + ".cc:3"},
        {"  signature: ", record->objectVal, "signature",
         "Invalid read " + row.escaped + "\\nf" + row.escaped + " (x" + row.escaped + ".cc:LINE)\\n",
         type + "\nf" + row.decoded + " (x" + row.decoded + ".cc:LINE)\n"},
    };
    for (const auto& field : fields) {
      const auto value = field.object.find(field.key);
      TEST_ASSERT(value != field.object.end() && value->second.stringVal == field.decoded,
                  name << " changed decoded JSON " << field.key);
      const auto start = yaml.find(field.yamlPrefix);
      TEST_ASSERT(start != std::string::npos, name << " missing YAML " << field.yamlPrefix);
      auto scalar = std::string_view(yaml).substr(start + field.yamlPrefix.size());
      scalar = scalar.substr(0, scalar.find('\n'));
      TEST_ASSERT(scalar == '"' + field.escaped + '"',
                  name << " escaped YAML " << field.key << " incorrectly");
      // The writer's double-quoted YAML scalars use JSON-compatible escapes.
      const auto decoded = json::Parser::parse(scalar);
      TEST_ASSERT(decoded && decoded->stringVal == field.decoded,
                  name << " changed decoded YAML " << field.key);
    }
    TEST_ASSERT(stats && stats->objectVal.contains("errorCounts"), name << " missing JSON error counts");
    const auto& counts = stats->objectVal.at("errorCounts").objectVal;
    TEST_ASSERT(counts.contains(type) && counts.at(type).numberVal == 1,
                name << " changed the JSON statistics key");
  }
  return true;
}

bool testMarkdownPunctuation(const std::string& baseline) {
  const std::string source = "cli_invocations_markdown.cc";
  const std::string target = "cli_invocations_markdown.log";
  const std::string report = "cli_invocations_markdown.md";
  const std::string type = R"(Invalid write *bold* _em_ ~~strike~~ [label](url) \path |)";
  const std::string input =
      "==1== " + type + "\n"
      "==1==    at 0x1: A::operator[](int) `left (" + source + ":1)\n"
      "==1==    by 0x2: right`(char*, char*) (x\\y|z.cc:3)\n";
  std::ofstream(source) << "a_b[i] * p < q && x | y;\r\n`code` &lt; \\end\n";
  std::ofstream(target) << input;

  bool passed = runCliTest("CLI Markdown Punctuation", {"-k", "--context", "1", "--markdown-report", report},
                           input, type);
  const std::string normal = read_file_to_string(report);
  std::filesystem::remove(report);
  passed &= runCliTest("CLI Markdown Diff Punctuation",
                       {"-k", "--context", "1", "--markdown-report", report, "--diff", baseline, target},
                       "", "New Errors: 1");
  const std::string diff = read_file_to_string(report);
  std::filesystem::remove(report);
  passed &= runCliTest("CLI HTML Diff With Context", {"-k", "--context", "1", "--html-report", "/dev/stdout", "--diff", baseline, target},
                       "", "<pre class=\"context\">");
  // The source can have changed since the baseline.
  passed &= runCliTest("CLI Markdown Fixed Error Without Context",
                       {"-k", "--context", "1", "--markdown-report", "/dev/stdout", "--diff", target, baseline},
                       "", "\n## Fixed Errors\n\n| Type | PID:TID | Details |\n|---|---|---|\n| <code>Invalid write ", 0, "Source Context");
  passed &= runCliTest("CLI Diff Without A Report", {"-k", "--context", "1", "--diff", target, baseline}, "", "Comparing...", 0,
                       "source context");
  std::filesystem::remove(target);
  std::filesystem::remove(source);

  const std::string expectedRow =
      "| <code>Invalid write &#42;bold&#42; &#95;em&#95; &#126;&#126;strike&#126;&#126; "
      "&#91;label&#93;(url) &#92;path &#124;</code> | 1:1 | "
      "<details><summary>Stack Trace</summary><br><pre>--- Source Context ---<br>"
      "&gt; a&#95;b&#91;i&#93; &#42; p &lt; q &amp;&amp; x &#124; y;<br>"
      "  &#96;code&#96; &amp;lt; &#92;end<br>"
      "A::operator&#91;&#93;(int) &#96;left (cli&#95;invocations&#95;markdown.cc:1)<br>"
      "right&#96;(char&#42;, char&#42;) (x&#92;y&#124;z.cc:3)</pre></details> |\n";
  TEST_ASSERT(normal.contains(expectedRow), "CLI Markdown Punctuation row\n" << normal);
  TEST_ASSERT(diff.contains(expectedRow) && diff.find("## Diff Summary") < diff.find(expectedRow),
              "CLI Markdown Diff Punctuation row\n" << diff);
  return passed;
}

// Which of three processes with one error each stay in the output, in order
bool testKeptProcesses() {
  const std::string input =
      "==00:00:00:01.000 11== Invalid read of size 4\n==00:00:00:01.000 11==    at 0x1: f (a.c:1)\n"
      "==00:00:00:01.000 11==    by 0x4: main (main.c:4)\n"
      "==00:00:00:01.000 11==  Address 0x10c040 is 0 bytes after a block of size 4 alloc'd\n"
      "==00:00:00:01.000 11==    at 0x5: malloc (vg_replace_malloc.c:1)\n"
      "==00:00:00:01.000 11==    by 0x5: make (alloc.c:5)\n==00:00:00:01.000 11== \n"
      "==00:00:00:02.000 22== Invalid write of size 4\n==00:00:00:02.000 22==    at 0x2: g (b.c:2)\n"
      "==00:00:00:02.000 22==    by 0x6: run (in /usr/lib/libz.so)\n==00:00:00:02.000 22== \n"
      "==00:00:00:03.000 33== Conditional jump or move depends on uninitialised value(s)\n"
      "==00:00:00:03.000 33==    at 0x3: h (c.c:3)\n==00:00:00:03.000 33== \n";
  const struct {
    std::vector<std::string> args;
    std::vector<long> expected;
  } cases[] = {
      {{"--include-pid", "22"}, {22}},
      {{"--include-pid", "11", "--include-pid", "33"}, {11, 33}},
      {{"--exclude-pid", "22"}, {11, 33}},
      {{"--exclude-pid", "11", "--exclude-pid", "33"}, {22}},
      {{"--after", "00:00:02"}, {22, 33}},
      {{"--before", "00:00:02"}, {11, 22}},
      {{"--after", "00:00:02", "--before", "00:00:02"}, {22}},
      {{"--include-type-rx", "Invalid (read|write)"}, {11, 22}},
      {{"--include-type", "Invalid write"}, {22}},
      {{"--include-type", "Invalid write", "--include-type-rx", "Invalid read"}, {11, 22}},
      {{"--include-function", "f", "--include-function-rx", "^g$"}, {11, 22}},
      {{"--exclude-function", "g"}, {11, 33}},
      {{"--exclude-function-rx", "^F$"}, {11, 22, 33}},
      {{"--include-function", "mai"}, {11}},
      {{"--include-source", "main.c"}, {11}},
      {{"--include-function", "make"}, {11}},
      {{"--include-function-rx", "mak"}, {11}},
      {{"--include-function", "malloc", "--include-source", "vg_replace_malloc.c"}, {11}},
      {{"--include-stack", "after a block"}, {11}},
      {{"--include-source", "alloc.c"}, {11}},
      {{"--include-source", "libz.so"}, {22}},
      {{"--exclude-source", "b.c"}, {11, 33}},
      {{"--exclude-source", "a.c:1", "--exclude-source", "c.c"}, {22}},
  };
  bool passed = true;
  for (const auto& test : cases) {
    std::vector<std::string> args{"-k", "--detailed-json", "--json-array"};
    args.insert(args.end(), test.args.begin(), test.args.end());
    std::string name = "CLI filters";
    for (const auto& arg : test.args) name += " " + arg;
    std::string output;
    passed &= runCliTest(name, args, input, "", 0, "", false, &output);
    std::vector<long> actual;
    if (const auto entries = json::Parser::parse(output)) {
      for (const auto& entry : entries->arrayVal) actual.push_back(entry.objectVal.at("pid").numberVal);
    }
    if (actual != test.expected) {
      std::cerr << "FAIL: " << name << " kept the wrong processes\n" << output << "\n";
      passed = false;
    }
  }
  return passed;
}

// A comparison names every new and every fixed error and its place.
bool testDiffLists() {
  const std::string baseline = "cli_diff_lists_baseline.log";
  const std::string target = "cli_diff_lists_target.log";
  const std::string common = "==11== Invalid read of size 4\n==11==    at 0x1: common (a.c:1)\n==11== \n";
  const std::string fixed = "==22== Invalid write of size 4\n==22==    at 0x2: fixed (b.c:2)\n==22== \n";
  const std::string first = "==33== Invalid free \"path\\name\"\n==33==    at 0x3: first (c.c:3)\n==33== \n";
  const std::string second = "==44== Mismatched free\n==44==    at 0x4: second (d.c:4)\n==44== \n";
  std::ofstream(baseline) << common << fixed;
  std::ofstream(target) << common << first << second;
  const std::string empty = "cli_diff_lists_empty.log";
  const std::string places = "cli_diff_lists_places.log";
  std::ofstream(empty) << "";
  std::ofstream(places) << "==1== Invalid read of size 1\n==1==    at 0x1: malloc (vg_replace_malloc.c:42)\n"
                           "==1==    by 0x2: f(\"x\") (a.c:3)\n==1== \n"
                           "==2== Invalid read of size 2\n==2==    at 0x1: ???\n==2== \n"
                           "==3== Invalid read of size 3\n==3==    at 0x1: (b.c:4)\n==3== \n"
                           "==4== Invalid free()\n==4== \n"
                           "==5== Invalid read of size 5\n==5==    at 0x1: g\r::error::h (c.c:5)\n==5== \n"
                           "==6==ERROR: AddressSanitizer: SEGV\n    #0 0x1  (/app+0x10)\n";
  const std::string placeLines = "  [Invalid read of size 1] 1 at f(\"x\") (a.c:3)\n"
                                 "  [Invalid read of size 2] 2 at ???\n"
                                 "  [Invalid read of size 3] 3 at b.c:4\n"
                                 "  [Invalid free()] 4\n"
                                 "  [Invalid read of size 5] 5 at g\n"
                                 "  [SEGV] 6 in /app\n";

  bool passed = true;
  std::string output;
  passed &= runCliTest("CLI Diff Lists JSON", {"-k", "--json", "--diff", baseline, target},
                       "", "", 0, "", false, &output);
  if (json::Parser::parse(output) != json::Parser::parse(R"({
        "stats": {"totalNew": 2, "totalFixed": 1, "totalCommon": 1, "regressionRate": 100, "fixRate": 50},
        "newErrors": [{"type": "Invalid free \"path\\name\"", "pid": 33, "function": "first", "location": "c.c:3",
                       "signature": "Invalid free \"path\\name\"\nfirst (c.c:LINE)\n"},
                      {"type": "Mismatched free", "pid": 44, "function": "second", "location": "d.c:4",
                       "signature": "Mismatched free\nsecond (d.c:LINE)\n"}],
        "fixedErrors": [{"type": "Invalid write of size 4", "pid": 22, "function": "fixed", "location": "b.c:2",
                         "signature": "Invalid write of size 4\nfixed (b.c:LINE)\n"}]
      })")) {
    std::cerr << "FAIL: CLI Diff Lists JSON\n" << output << "\n";
    passed = false;
  }
  for (const std::string option : {"--json-array", "--detailed-json"}) {
    std::string same;
    passed &= runCliTest("CLI Diff Lists JSON With " + option, {"-k", option, "--diff", baseline, target}, "", "", 0, "", false, &same);
    passed &= expect_text("CLI Diff Lists JSON With " + option, same, output);
  }
  for (const auto& [from, to] : {std::pair{empty, places}, {places, empty}}) {
    passed &= runCliTest("CLI Diff Places JSON", {"-k", "--json", "--diff", from, to}, "", R"json([
    {
      "type": "Invalid read of size 1",
      "pid": 1,
      "function": "f(\"x\")",
      "location": "a.c:3",
      "signature": "Invalid read of size 1\nf(\"x\") (a.c:LINE)\n"
    },
    {
      "type": "Invalid read of size 2",
      "pid": 2,
      "function": "???",
      "signature": "Invalid read of size 2\n???\n"
    },
    {
      "type": "Invalid read of size 3",
      "pid": 3,
      "location": "b.c:4",
      "signature": "Invalid read of size 3\n(b.c:LINE)\n"
    },
    {
      "type": "Invalid free()",
      "pid": 4,
      "signature": "Invalid free()\n"
    },
    {
      "type": "Invalid read of size 5",
      "pid": 5,
      "function": "g\r::error::h",
      "location": "c.c:5",
      "signature": "Invalid read of size 5\ng ::error::h (c.c:LINE)\n"
    },
    {
      "type": "SEGV",
      "pid": 6,
      "location": "in /app",
      "signature": "SEGV\n(/app+0x10)\n"
    }
  ])json", 0, "", false);
  }

  const std::string heading = "\n=== Diff Report ===\n";
  const std::string separator = "-------------------\n";
  for (const auto& [from, to, expected] : std::vector<std::tuple<std::string, std::string, std::string>>{
           {baseline, target, heading + "Baseline: 2 errors\nTarget:   3 errors\n" + separator +
                "New Errors: 2\nFixed Errors: 1\n\nNEW ERRORS LIST:\n"
                "  [Invalid free \"path\\name\"] 33 at first (c.c:3)\n  [Mismatched free] 44 at second (d.c:4)\n"
                "\nFIXED ERRORS LIST:\n  [Invalid write of size 4] 22 at fixed (b.c:2)\n"},
           {target, baseline, heading + "Baseline: 3 errors\nTarget:   2 errors\n" + separator +
                "New Errors: 1\nFixed Errors: 2\n\nNEW ERRORS LIST:\n  [Invalid write of size 4] 22 at fixed (b.c:2)\n"
                "\nFIXED ERRORS LIST:\n"
                "  [Invalid free \"path\\name\"] 33 at first (c.c:3)\n  [Mismatched free] 44 at second (d.c:4)\n"},
           {empty, places, heading + "Baseline: 0 errors\nTarget:   6 errors\n" + separator +
                "New Errors: 6\nFixed Errors: 0\n\nNEW ERRORS LIST:\n" + placeLines},
           {places, empty, heading + "Baseline: 6 errors\nTarget:   0 errors\n" + separator +
                "New Errors: 0\nFixed Errors: 6\n\nFIXED ERRORS LIST:\n" + placeLines},
           {baseline, baseline, heading + "Baseline: 2 errors\nTarget:   2 errors\n" + separator +
                "New Errors: 0\nFixed Errors: 0\n"}}) {
    output.clear();
    passed &= runCliTest("CLI Diff Lists Text", {"-k", "--diff", from, to}, "", "", 0, "", false, &output);
    if (output != expected) {
      std::cerr << "FAIL: CLI Diff Lists Text from " << from << " to " << to << ":\n" << output << "\n";
      passed = false;
    }
  }
  // The reports have the three counts, two rates and, for each list that is not empty, a heading, a table and all errors.
  const std::regex part(R"(Errors(?:</td><td>| \| )(\d+)|(?:<h2>|\n## )(\w+ Errors)|(?:badge-err">|<code>)([\w ]+\w))"
                        R"(|(<tbody>|\n\| Type |</tbody></table>|</body></html>)|(\d+\.\d)%)");
  const std::string one = "Invalid write of size 4\n";
  const std::string two = "Invalid free\nMismatched free\n";
  const std::string three = "Invalid read of size 4\n" + two;
  for (const auto& [option, table, tableEnd, end] : std::vector<std::array<std::string, 4>>{
           {"--html-report", "<tbody>\n", "</tbody></table>\n", "</body></html>\n"},
           {"--markdown-report", "\n| Type \n", "", ""}}) {
    for (const auto& [from, to, expected] : std::vector<std::array<std::string, 3>>{
             {baseline, target, "2\n100.0\n1\n50.0\n1\nNew Errors\n" + table + two + tableEnd + "Fixed Errors\n" + table + one + tableEnd},
             {target, baseline, "1\n33.3\n2\n66.7\n1\nNew Errors\n" + table + one + tableEnd + "Fixed Errors\n" + table + two + tableEnd},
             {empty, target, "3\n100.0\n0\n0.0\n0\nNew Errors\n" + table + three + tableEnd},
             {target, empty, "0\n0.0\n3\n100.0\n0\nFixed Errors\n" + table + three + tableEnd},
             {baseline, baseline, "0\n0.0\n0\n0.0\n2\n"},
             {empty, empty, "0\n0.0\n0\n0.0\n0\n"}}) {
      std::string text, found;
      passed &= runCliTest("CLI Diff Report " + option, {"-k", "--diff", from, option, "/dev/stdout", to}, "", "", 0,
                           "Statistics", false, &text);
      for (std::sregex_iterator it(text.begin(), text.end(), part), last; it != last; ++it) {
        found += it->str(1) + it->str(2) + it->str(3) + it->str(4) + it->str(5) + '\n';
      }
      passed &= expect_text("CLI Diff Report " + option + " from " + from + " to " + to, found, expected + end);
    }
  }
  std::filesystem::remove(baseline);
  std::filesystem::remove(target);
  std::filesystem::remove(empty);
  std::filesystem::remove(places);
  return passed;
}

// Statistics, the memory report and rotated files
bool testStatsMemoryAndRotation() {
  const std::string read = "==10== Invalid read of size 4\n==10==    at 0x1: a (m.c:1)\n==10== \n";
  const std::string log = read + read +
                          "==10== Thread 2:\n==10== Invalid read of size 4\n==10==    at 0x3: b (m.c:2)\n==10== \n"
                          "==20== Invalid write of size 4\n==20==    at 0x4: c (m.c:3)\n==20== \n"
                          "==20== Conditional jump or move depends on uninitialised value(s)\n==20==    at 0x5: d (m.c:4)\n";
  const std::string size = std::to_string(log.size());
  const std::string readText = "==10== Invalid read of size 4\n==10==    a (m.c:1)\n\n";
  const std::string text = readText + readText +
                           "==10== Thread 2:\n==10== Invalid read of size 4\n==10==    b (m.c:2)\n\n"
                           "==20== Invalid write of size 4\n==20==    c (m.c:3)\n\n";
  const std::string file = "cli_report.txt";
  std::string output;

  const std::string counts = R"({"linesRead":15,"bytesProcessed":)" + size +
                             R"(,"blocksFound":5,"uniqueBlocks":3,"filteredCount":1,"parseErrors":0,)"
                             R"("errorCounts":{"Invalid read of size 4":2,"Invalid write of size 4":1})";
  const std::string perThread = R"(,"errorCountsByTid":{"1":2,"2":1},"errorCountsByPid":{"10":2,"20":1})";
  bool passed = true;
  for (const std::string option : {"--unique", "--detailed-stats"}) {
    const std::string expected = counts + (option == "--unique" ? "" : perThread) + "}";
    passed &= runCliTest("CLI Stats JSON " + option,
                         {"-k", "--exclude-type", "Conditional", option, "--stats-json", file}, log, "");
    const std::string stats = read_file_to_string(file);
    passed &= json::Parser::parse(stats) == json::Parser::parse(expected) ||
              expect_text("CLI Stats JSON " + option, stats, expected);
  }

  // Two processes and two threads have the same error. Another one names no process.
  const std::string segv =
      "ERROR: AddressSanitizer: SEGV on unknown address\n    #0 0x1 in f m.c:1\nSUMMARY: AddressSanitizer: SEGV m.c:1 in f\n";
  passed &= runCliTest("CLI Stats Of A Shared Error", {"-k", "--detailed-stats", "--stats-json", file},
                       segv + "==30==" + segv + read + "==20== Thread 2:\n==20== Invalid read of size 4\n==20==    at 0x1: a (m.c:1)\n==20== \n" + read, "");
  const auto shared = json::Parser::parse(read_file_to_string(file));
  TEST_ASSERT(shared && shared->objectVal.at("uniqueBlocks").numberVal == 2 &&
                  shared->objectVal.at("errorCountsByPid") == *json::Parser::parse(R"({"10":1,"20":1,"30":1})") &&
                  shared->objectVal.at("errorCountsByTid") == *json::Parser::parse(R"({"1":1,"2":1})"),
              "CLI statistics of a shared error: " << read_file_to_string(file));

  passed &= runCliTest("CLI Memory Report", {"-k", "--exclude-type", "Conditional", "-M"}, log, "", 0, "", false, &output);
  passed &= expect_text("CLI Memory Report leaves standard output alone", output, text);
  passed &= runCliTest("CLI Memory Report", {"-k", "--exclude-type", "Conditional", "-M", "-o", file}, log, "", 0, "",
                       true, &output);
  passed &= expect_text("CLI Output File", read_file_to_string(file), text);
  passed &= expect_text("CLI Memory Report", std::regex_replace(output, std::regex(": [1-9][0-9]* MB\n"), ": N MB\n"),
                        "Memory usage during starting processing for -: N MB\n"
                        "Memory usage during completed processing for -: N MB\n"
                        "Log Analysis Summary\n====================\n"
                        "Lines Read:      15\nBytes Processed: " + size + "\nBlocks Found:    5\nUnique Blocks:   3\n"
                        "Filtered Out:    1\nParse Errors:    0\n\n"
                        "Error Counts by Type:\n  2: Invalid read of size 4\n  1: Invalid write of size 4\n\n"
                        "Error Counts by Thread ID:\n  TID 1: 2\n  TID 2: 1\n\n"
                        "Error Counts by Process ID:\n  PID 10: 2\n  PID 20: 1\n");

  // Every entry fills a file of 1 MB for more than a half; two old files are kept. The third entry is no error.
  std::vector<std::string> large;
  for (const char letter : {'a', 'b', 'c', 'd'}) {
    large.push_back((letter == 'c' ? "==1== Memcheck, " : "==1== Invalid read ") + std::string(600 * 1024, letter) + "\n\n");
  }
  std::string largeLog;
  for (const auto& entry : large) largeLog += entry.substr(0, entry.size() - 1) + "==1== \n";
  passed &= runCliTest("CLI Rotate", {"-k", "--rotate-size-mb", "1", "--rotate-backups", "2", "-o", file}, largeLog, "");
  const std::string rotated[] = {file, file + ".1", file + ".2"};
  for (size_t i = 0; i < 3; ++i) {
    const std::string actual = read_file_to_string(rotated[i]);
    if (actual != large[3 - i]) {
      std::cerr << "FAIL: CLI Rotate " << rotated[i] << " has " << actual.size() << " bytes: " << actual.substr(0, 40) << "\n";
      passed = false;
    }
    std::filesystem::remove(rotated[i]);
  }
  if (std::filesystem::remove(file + ".3")) {
    std::cerr << "FAIL: CLI Rotate keeps a third old file\n";
    passed = false;
  }
  passed &= runCliTest("CLI Rotate Without Backups", {"-k", "--rotate-size-mb", "1", "--rotate-backups", "0", "-o", file},
                       largeLog, "");
  if (read_file_to_string(file) != large[3] || std::filesystem::exists(file + ".1")) {
    std::cerr << "FAIL: CLI Rotate Without Backups keeps old entries\n";
    passed = false;
  }
  // A file of exactly 1 MB is not too large, one byte more is.
  constexpr std::size_t half = 512 * 1024;
  for (const std::size_t second : {half, half + 1}) {
    const std::string start = "==1== Invalid write ";
    std::string twoEntries;
    for (const std::size_t bytes : {half, second}) {
      twoEntries += start + std::string(bytes - start.size() - 2, 'x') + "\n==1== \n";
    }
    passed &= runCliTest("CLI Rotate At The Limit", {"-k", "--rotate-size-mb", "1", "-o", file}, twoEntries, "");
    if (std::filesystem::remove(rotated[1]) != (second > half)) {
      std::cerr << "FAIL: CLI Rotate At The Limit with " << second << " bytes\n";
      passed = false;
    }
  }
  passed &= runCliTest("CLI Rotate JSON Lines", {"-k", "--json", "--rotate-size-mb", "1", "--rotate-backups", "2",
                                               "-o", file}, largeLog, "");
  if (!std::filesystem::remove(rotated[1])) {
    std::cerr << "FAIL: CLI Rotate JSON Lines did not create " << rotated[1] << "\n";
    passed = false;
  }
  std::filesystem::remove(rotated[0]);
  std::filesystem::remove(rotated[2]);
  // Without its file the program must not pass over the errors of the next input in silence.
  std::filesystem::create_directory(rotated[1]);
  std::ofstream(rotated[2]) << read;
  passed &= runCliTest("CLI Rotate Fails", {"-k", "-o", file, "--rotate-size-mb", "1", "-", rotated[2]}, largeLog,
                       "Error processing file " + rotated[2] + ": Could not write to " + file, 1);
  for (const auto& name : rotated) std::filesystem::remove(name);

  // The names of the old files must not belong to a log that may be unread, or to a report.
  const std::string old = file + ".2";
  const std::string firstBackup = file + ".1";
  const std::string link = "cli_link_to_old_report";
  const std::string elsewhere = "cli_elsewhere/" + old;
  const std::string other = "cli_other.2";
  std::filesystem::remove(link);
  std::filesystem::create_symlink(old, link);
  std::filesystem::create_directory("cli_elsewhere");
  for (const auto& name : {elsewhere, other}) std::ofstream(name) << read;
  passed &= runCliTest("CLI Input Path with Dot Components", {"-k", "./cli_elsewhere/./" + old}, "", readText);
  const std::pair<std::vector<std::string>, int> names[] = {
      {{"1", old}, 1}, {{"1", link}, 1}, {{"1", "--diff", old, "-"}, 1}, {{"1", "-", "--csv-output", old}, 1},
      {{"1", "-", "--csv-output", firstBackup}, 1}, {{"1", "--dump-config", old}, 1},
      {{"1", "--rotate-backups", "1", old}, 0}, {{"1", elsewhere}, 0}, {{"1", other}, 0}, {{"0", old}, 0}};
  for (const auto& [more, exitCode] : names) {
    std::ofstream(old) << read;
    std::ofstream(firstBackup) << read;
    std::vector<std::string> args{"-k", "-o", file, "--rotate-backups", "2", "--rotate-size-mb"};
    args.insert(args.end(), more.begin(), more.end());
    const auto& backup = more.back() == firstBackup ? firstBackup : old;
    passed &= runCliTest("CLI Rotate over " + more.back(), args, "", exitCode ? "'" + backup + "' is also" : "", exitCode);
    if (read_file_to_string(old) != read || read_file_to_string(firstBackup) != read ||
        std::filesystem::remove(file) != (exitCode == 0)) {
      std::cerr << "FAIL: CLI Rotate over " << more.back() << " wrote a file\n";
      passed = false;
    }
  }
  for (const auto& name : {link, old, firstBackup, other, elsewhere, std::string("cli_elsewhere")})
    std::filesystem::remove(name);
  return passed;
}

// SIGHUP reads the config file again, and the filters of the command line stay.
bool testConfigReload() {
  const std::string config = "cli_reload.json";
  const auto exclude = [&](const std::string& type) {
    std::ofstream(config) << R"({"exclude":{"types":[")" << type << R"("]}})";
  };
  const auto excludeRead = [&] { exclude("Invalid read"); };
  const std::string read = "==1== Invalid read\n==1== \n";
  const std::string written = "==1== Invalid write\n==1== \n";
  const std::string freed = "==1== Invalid free\n==1== \n";
  std::string output;

  exclude("Invalid write");
  bool passed = runCliTest("CLI Reload Live", {"-k", "--config", config, "--exclude-type", "Invalid free"},
                           written + freed + read, "", 0, "", false, &output, SIGHUP, excludeRead, read + freed + written);
  passed &= expect_text("CLI Reload Live", output, "==1== Invalid read\n\n==1== Invalid write\n\n");

  // Without -k nothing is printed before the end. The report of 1 MB comes with the last line, so all has been read then.
  const std::string half = std::string(512 * 1024, 'x') + "\n";
  exclude("Invalid write");
  passed &= runCliTest("CLI Reload Trimmed", {"-p", "--config", config}, written + read + half + half,
                       "==1== Invalid write\n\n", 0, "Invalid read", true, nullptr, SIGHUP, excludeRead);

  exclude("Invalid write");
  passed &= runCliTest("CLI Reload Refused", {"-k", "--config", config}, read,
                       "Warning: Config reload failed, keeping the current filters: ", 0, "Invalid write", true, nullptr,
                       SIGHUP, [&] { std::ofstream(config) << "{"; }, written);
  const std::string rules = "cli_reload.supp";
  std::ofstream(rules) << "{\nknown\nMemcheck:Addr4\nfun:known\n}\n";
  std::ofstream(config) << "{}";
  passed &= runCliTest("CLI Reload Suppressions", {"-k", "--config", config}, read, "Invalid read", 0, "known", true,
                       nullptr, SIGHUP, [&] { std::ofstream(config) << R"({"suppressions":["cli_reload.supp"]})"; },
                       "==1== Invalid read of size 4\n==1==    at 0x1: known (a.c:1)\n==1== \n");
  // Both sides of a comparison need the same filters.
  const std::string baseline = "cli_reload_baseline.log";
  std::ofstream(baseline) << read;
  passed &= runCliTest("CLI Reload In A Comparison", {"-k", "--config", config, "--diff", baseline}, read, "", -SIGHUP,
                       "", true, nullptr, SIGHUP);
  passed &= runCliTest("CLI Hangup Without A Config File", {"-k"}, read, "Invalid read", -SIGHUP, "", true, nullptr, SIGHUP);
  std::filesystem::remove(baseline);
  std::filesystem::remove(rules);
  std::filesystem::remove(config);
  return passed;
}

int main(int argc, char* argv[]) {
  if (const auto name = std::filesystem::path(argv[0]).filename(); name == "gzip" || name == "zstd") {
    return standInCompressor(argc > 1 && std::string_view(argv[1]) == "-dc");
  }
  unsetenv("POSIXLY_CORRECT"); // with it no option can follow a file name
  // The build puts the program and its tests into one folder. Absolute, because a test changes the current folder.
  programPath = (std::filesystem::absolute(argv[0]).parent_path() / "vglog-filter").string();
  if (access(programPath.c_str(), X_OK) != 0) {
    std::cerr << "FAIL: there is no program to test at " << programPath << "\n";
    return 1;
  }
  bool passed = testJsonNesting();
  passed &= testCompressorSignals();

  std::string err1 = "==12345== ErrOne\n==12345==    at f (f.c:1)\n==12345==\n";
  std::string err2 = "==12345== ErrTwo\n==12345==    at f (f.c:1)\n==12345==\n";
  std::string err3 = "==12345== ErrThree\n==12345==    at f (f.c:1)\n==12345==\n";

  passed &= runCliTest("CLI Max Errors", {"-k", "--max-errors", "2"}, err1 + err2 + err3,
                       "ErrTwo", 0, "ErrThree");

  const std::string maxErrRead =
      "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n";
  const std::string maxErrWrite4 =
      "==1== Invalid write of size 4\n==1==    at 0x1: g (f.c:2)\n";
  const std::string maxErrWrite8 =
      "==1== Invalid write of size 8\n==1==    at 0x1: h (f.c:3)\n";
  const std::string maxErrWrite16 =
      "==1== Invalid write of size 16\n==1==    at 0x1: i (f.c:4)\n";
  const std::string maxErrLog = maxErrRead + maxErrWrite4 + maxErrWrite8;

  passed &= runCliTest("CLI Max Errors Skips Filtered",
                       {"-k", "--max-errors", "1", "--exclude-type", "Invalid read"}, maxErrLog,
                       "Invalid write of size 4", 0, "Invalid write of size 8");
  passed &= runCliTest("CLI Max Errors Stops Reading", {"-k", "-p", "--max-errors", "2"}, maxErrLog,
                       "Lines Read:      5\n", 0, "Invalid write of size 8");
  passed &= runCliTest("CLI Max Errors Skips Duplicates", {"-k", "--unique", "--max-errors", "2"},
                       maxErrRead + maxErrRead + maxErrWrite4 + maxErrWrite8,
                       "Invalid write of size 4", 0, "Invalid write of size 8");
  passed &= runCliTest("CLI Max Errors Held Blocks",
                       {"--max-errors", "1", "--exclude-type", "Invalid read"}, maxErrLog,
                       "Invalid write of size 4", 0, "Invalid write of size 8");

  const std::string maxErrFile1 = "cli_invocations_maxerr_1.log";
  const std::string maxErrFile2 = "cli_invocations_maxerr_2.log";
  const std::string maxErrConfig = "cli_invocations_maxerr_config.json";
  const std::string maxErrMissing = "cli_invocations_maxerr_missing.log";
  const std::string maxErrBadTcp = "tcp://missing-port";
  std::ofstream(maxErrFile1) << maxErrRead << maxErrWrite4;
  std::ofstream(maxErrFile2) << maxErrWrite8 << maxErrWrite16;
  std::ofstream(maxErrConfig) << R"({"jobs": 4})";
  passed &= runCliTest("CLI Max Errors Skips Stdin and Malformed TCP After File",
                       {"-k", "-p", "--config", maxErrConfig, "--max-errors", "1",
                        "--exclude-type", "Invalid read", maxErrFile1, "-", maxErrBadTcp},
                       "", "Lines Read:      4\n", 0, "Processing -:");
  passed &= runCliTest("CLI Max Errors Across Inputs",
                       {"-k", "--config", maxErrConfig, "--max-errors", "2",
                        "--exclude-type", "Invalid read", maxErrFile1, maxErrFile2},
                       "", "Invalid write of size 8", 0, "Invalid write of size 16");
  passed &= runCliTest("CLI Max Errors Skips Missing File After Stdin",
                       {"--max-errors", "1", "-", maxErrMissing},
                       maxErrRead, "Invalid read of size 4", 0, maxErrMissing);
  passed &= runCliTest("CLI Max Errors Skips Missing Gzip After Stdin",
                       {"-k", "--max-errors", "1", "-", maxErrMissing + ".gz"},
                       maxErrRead, "Invalid read of size 4", 0, maxErrMissing);
  passed &= runCliTest("CLI Max Errors Skips Missing Zstd After File",
                       {"--config", maxErrConfig, "--max-errors", "1", "--exclude-type", "Invalid read",
                        maxErrFile1, maxErrMissing + ".zst"},
                       "", "Invalid write of size 4", 0, maxErrMissing);

  std::string maxErrOutput;
  passed &= runCliTest("CLI Max Errors Preserves Earlier Input Failure",
                       {"--max-errors", "2", "-", maxErrMissing, maxErrFile2, maxErrBadTcp},
                       maxErrRead, "Failed to open file: " + maxErrMissing + ": ", 1, maxErrBadTcp,
                       true, &maxErrOutput);
  if (!maxErrOutput.contains("Invalid write of size 8") || maxErrOutput.contains("Invalid write of size 16")) {
    std::cerr << "FAIL: CLI Max Errors output after earlier input failure\n" << maxErrOutput << '\n';
    passed = false;
  }
  passed &= runCliTest("CLI Max Errors Zero Is Unlimited",
                       {"--max-errors", "0", maxErrFile1, maxErrFile2}, "", "Invalid write of size 16");
  passed &= runCliTest("CLI Max Errors Validates Later Paths Upfront",
                       {"--max-errors", "1", maxErrFile1, std::filesystem::absolute(maxErrMissing).string()},
                       "", "Absolute paths are not allowed", 1, "Invalid read of size 4");
  passed &= runCliTest("CLI Max Errors Leaves Diff Loading Unlimited",
                       {"--max-errors", "1", "--diff", maxErrFile1, maxErrFile1, maxErrFile2},
                       "", "Baseline: 2 errors\nTarget:   4 errors\n");

  const std::string maxErrStats = "cli_invocations_maxerr_stats.json";
  passed &= runCliTest("CLI Max Errors JSON Output Across Inputs",
                       {"--config", maxErrConfig, "--max-errors", "2", "--exclude-type", "Invalid read",
                        "--unique", "--json-array", "--stats-json", maxErrStats,
                        maxErrFile1, "-", maxErrFile2, maxErrMissing},
                       maxErrWrite4 + maxErrWrite8, "Invalid write of size 8", 0, "Invalid read",
                       true, &maxErrOutput);
  const auto maxErrEntries = json::Parser::parse(maxErrOutput);
  if (!maxErrEntries || !maxErrEntries->isArray() || maxErrEntries->arrayVal.size() != 2) {
    std::cerr << "FAIL: CLI Max Errors expected a JSON array with two entries\n" << maxErrOutput << '\n';
    passed = false;
  }
  {
    const std::string stats = read_file_to_string(maxErrStats);
    if (!stats.contains(R"("linesRead":8,)") || !stats.contains(R"("blocksFound":4,)") ||
        !stats.contains(R"("uniqueBlocks":2,)") || !stats.contains(R"("filteredCount":1,)")) {
      std::cerr << "FAIL: CLI Max Errors final statistics\n" << stats << '\n';
      passed = false;
    }
  }

  {
    constexpr size_t mb = 1024 * 1024;
    const std::string line = "==1==  " + std::string(mb - 8, 'x') + '\n';
    std::string block = "==1== Invalid read\n";
    for (int i = 0; i < 10; ++i) block += line;
    block.resize(10 * mb - 1); // Leave room for the final newline.
    block.back() = ' ';        // An address is no part of a word.

    const std::string tooLarge = "Block too large (max 10485760 bytes)";
    passed &= runCliTest("CLI Block At Limit After Scrubbing", {"-k"}, block + "0x1\n", block + "\n\n");
    passed &= runCliTest("CLI Verbose Block Counts Addresses", {"-k", "-v"}, block + "0x1\n",
                         tooLarge, 1, "Invalid read");

    // From files, because the program ends before it reads the last line.
    block += "x\ntail\n";
    std::ofstream(maxErrFile1) << block;
    std::string output;
    passed &= runCliTest("CLI Block One Byte Over Limit", {"-k", "-p", maxErrFile1}, "", tooLarge, 1,
                         "Invalid read", true, &output);
    const auto bytesRead = block.size() - std::string("tail\n").size();
    if (!output.contains("Lines Read:      11\nBytes Processed: " + std::to_string(bytesRead) + '\n') ||
        !output.contains(" MB)\nError processing file " + maxErrFile1)) {
      std::cerr << "FAIL: CLI counts and progress of an oversized block\n" << output << '\n';
      passed = false;
    }
    std::ofstream(maxErrFile1) << maxErrWrite4 << block;
    passed &= runCliTest("CLI Complete Entry Before Oversized Block",
                         {"-k", "--config", maxErrConfig, maxErrFile1}, "", "Invalid write of size 4", 1,
                         "Invalid read");
    passed &= runCliTest("CLI Next File After Oversized Block", {"-k", maxErrFile1, maxErrFile2},
                         "", "Invalid write of size 8", 1, "Invalid read");
  }
  std::filesystem::remove(maxErrFile1);
  std::filesystem::remove(maxErrFile2);
  std::filesystem::remove(maxErrConfig);
  std::filesystem::remove(maxErrStats);

  const std::string kindWrite =
      "==1== Invalid write of size 4\n==1==    at 0x1: f (f.c:2)\n";
  const std::string kindLeak =
      "==1== 8 bytes in 1 blocks are definitely lost in loss record 1 of 2\n"
      "==1==    at 0x1: malloc (vg_replace_malloc.c:1)\n==1==    by 0x1: f (f.c:9)\n";
  const std::string kindLeakAgain =
      "==1== 16 bytes in 1 blocks are definitely lost in loss record 2 of 2\n"
      "==1==    at 0x1: malloc (vg_replace_malloc.c:1)\n==1==    by 0x1: f (f.c:9)\n"
      "==1== 41 (+41) bytes in 2 (+2) blocks are definitely lost in new loss record 2 of 2\n" // of a check for changes
      "==1==    at 0x1: malloc (vg_replace_malloc.c:1)\n==1==    by 0x1: f (f.c:9)\n";
  const std::string kindLog = maxErrRead + kindWrite + kindLeak + kindLeakAgain;
  for (const char* depth : {"1", "0"}) {
    std::string output;
    passed &= runCliTest(std::string("CLI Unique Kinds Depth ") + depth,
                         {"-k", "--unique", "--depth", depth, "--json"}, kindLog,
                         "Invalid write of size 4", 0, "16 bytes in 1 blocks", true, &output);
    if (std::count(output.begin(), output.end(), '\n') != 3 ||
        output.find("Invalid read of size 4") == std::string::npos ||
        output.find("definitely lost") == std::string::npos) {
      std::cerr << "FAIL: CLI Unique Kinds content\n" << output << "\n";
      passed = false;
    }
  }
  for (const char* option : {"--unique", "-v"}) {  // the addresses in a headline do not make another kind
    passed &= runCliTest("CLI Unique Headline Addresses", {"-k", "--unique", option, "-p"},
                         "==1== Source and destination overlap in memcpy(0x40, 0x44, 8)\n==1==    at 0x1: f (f.c:1)\n"
                         "==1== \n"
                         "==1== Source and destination overlap in memcpy(0x50, 0x54, 8)\n==1==    at 0x1: f (f.c:1)\n",
                         "Unique Blocks:   1\n");
    passed &= runCliTest("CLI Headline Addresses In Counts", {"-k", option, "-p"},
                         "==1== Thread #1 unlocked a not-locked lock at 0x40\n==1==    at 0x1: f (f.c:1)\n==1== \n"
                         "==1== Thread #2 unlocked a not-locked lock at 0x50\n==1==    at 0x1: g (g.c:1)\n",
                         "  2: Thread #N unlocked a not-locked lock at\n");
  }
  // The handlers of an emulator can have a hexadecimal number in their names.
  passed &= runCliTest("CLI Numbers In Names", {"-k", "--unique"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: op_0x1F (op.c:4)\n==1== \n"
                       "==1== Invalid read of size 4\n==1==    at 0x2: op_0x2F (0x2F_op.c:5)\n==1==    by 0x3: mul_10x20 (op.c:6)\n",
                       "==1==    op_0x1F (op.c:4)\n\n==1== Invalid read of size 4\n==1==    op_0x2F (0x2F_op.c:5)\n"
                       "==1==    mul_10x20 (op.c:6)\n");
  passed &= runCliTest("CLI Numbers In Sanitizer Names", {"-k"},
                       "==1==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in op_0x1F 0x1F_op.c:4\n    #1 0x2  (<unknown module>)\n",
                       "    #0 0xADDR in op_0x1F 0x1F_op.c:4\n    #1 0xADDR  (<unknown module>)\n");
  passed &= runCliTest("CLI Number In Front Of A Sanitizer Report", {"-k"},
                       "42==1==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in f f.c:4\n0x602000000014 is located\n",
                       "\n0xADDR is located\n");
  const std::string leakLog =
      "==1== 8 bytes in 1 blocks are definitely lost in loss record 1 of 3\n==1==    at 0x1: a (l.c:5)\n==1== \n"
      "==1== 16 bytes in 1 blocks are definitely lost in loss record 2 of 3\n==1==    at 0x1: b (l.c:6)\n==1== \n"
      "==1== 32 bytes in 1 blocks are possibly lost in loss record 3 of 3\n==1==    at 0x1: c (l.c:7)\n";
  passed &= runCliTest("CLI Leak Counts", {"-k", "-p"}, leakLog,
                       "Error Counts by Type:\n  2: definitely lost\n  1: possibly lost\n", 0, "Process ID"); // one process
  const std::string leakStats = "cli_invocations_leak_stats.json";
  passed &= runCliTest("CLI Leak Counts JSON", {"-k", "--stats-json", leakStats}, leakLog,
                       "16 bytes in 1 blocks are definitely lost in loss record 2 of 3");
  {
    const std::string stats = read_file_to_string(leakStats);
    if (!stats.contains(R"("definitely lost":2)") || !stats.contains(R"("possibly lost":1)") ||
        stats.contains("loss record")) {
      std::cerr << "FAIL: CLI Leak Counts JSON content\n" << stats << '\n';
      passed = false;
    }
  }
  std::filesystem::remove(leakStats);
  const std::string kindBaseline = "cli_invocations_kind_baseline.log";
  const std::string kindTarget = "cli_invocations_kind_target.log";
  std::ofstream(kindBaseline) << maxErrRead;
  std::ofstream(kindTarget) << kindLog;
  passed &= runCliTest("CLI Diff Kinds", {"-k", "--diff", kindBaseline, kindTarget},
                       "", "New Errors: 2");

  const auto cppError = [](const std::string& function) {
    return "==1== Invalid read\n==1==    at 0x1: " + function + " (x.cc:3)\n";
  };
  const std::string less = "operator<(A, B<int>)";
  const std::string lessEqual = "operator<=(A, B<int>)";
  const std::string shift = "operator<<(A, B<int>)";
  const std::string intMap = "std::map<int, std::vector<int> >::f";
  const std::string longMap = "std::map<long, std::vector<long>>::f";
  struct SignatureCase {
    std::string function;
    std::string signature;
  };
  const SignatureCase cppCases[] = {
      {less, "operator<(A, B<T>)"},
      {lessEqual, "operator<=(A, B<T>)"},
      {shift, "operator<<(A, B<T>)"},
      {"A<int>::operator \t<<=(B<long>)", "A<T>::operator <<=(B<T>)"},
      {"ns::operator<=>(A, B<int>)", "ns::operator<=>(A, B<T>)"},
      {"operator<<<Box<int>>(A)", "operator<<<T>(A)"},
      {"operator< <int>(B<char>)", "operator< <T>(B<T>)"},
      {"F<&A::operator<=>, &A::operator>, &A::operator>=, &A::operator>>, &A::operator>>=, &A::operator->>::g", "F<T>::g"},
      {"std::enable_if<(sizeof (int))>=(4), void>::type read<int>(int*)", "std::enable_if<T>::type read<T>(int*)"},
      {"myoperator<int>::some_operator<long>", "myoperator<T>::some_operator<T>"},
      {intMap, "std::map<T>::f"},
      {"A<B<C<int>>>::f<long><D<char> >", "A<T>::f<T><T>"},
      {"f>(A<int>>)", "f>(A<T>>)"},
      {"std::enable_if<(sizeof (int))<(8), int>::type f<int>(int*)", "std::enable_if<T>::type f<T>(int*)"},
      {"std::enable_if<((sizeof (int))>(2)), int>::type g<int>(int*)", "std::enable_if<T>::type g<T>(int*)"},
      {"S<(1<<3)>::h(int*)", "S<T>::h(int*)"},
      {"S<(a->*b)>::f()", "S<T>::f()"},
      {"f<S<(1>0)> >(int)", "f<T>(int)"},
      {"{lambda(int)#1}::operator()<int>(int) const", "{lambda(int)#1}::operator()<T>(int) const"},
      {"S<{lambda(int)#1}::operator()<int>(int) const>::call()", "S<T>::call()"},
      {"A<int>::f<(1>0", "A<T>::f<(1>0"},
      {"A<int>::f<B<char>", "A<T>::f<B<char>"}};
  std::string cppLog;
  for (const auto& row : cppCases) cppLog += cppError(row.function);
  cppLog += cppError(longMap);
  for (const auto& args : {std::vector<std::string>{"-k", "--unique", "--json-array"},
                           {"-k", "-v", "--unique", "--json-array"}}) {
    std::string output;
    passed &= runCliTest("CLI Unique C++ Signatures", args, cppLog, intMap, 0, longMap, false, &output);
    for (const auto& row : cppCases) {
      if (!output.contains("\"signature\":\"Invalid read\\n" + row.signature + " (x.cc:LINE)\\n\"")) {
        std::cerr << "FAIL: CLI signature for " << row.function << "\n" << output << "\n";
        passed = false;
      }
    }
  }
  const std::string openings(100'000, '<');
  passed &= runCliTest("CLI Unfinished Template", {"-k", "--json"}, cppError(openings),
                       "\"signature\":\"Invalid read\\n" + openings + " (x.cc:LINE)\\n\"");
  passed &= runCliTest("CLI C++ JSON Function", {"-k", "-v", "--detailed-json"}, cppError(intMap),
                       "\"function\":\"" + intMap + "\"");
  passed &= runCliTest("CLI C++ YAML Signature", {"-k", "--yaml-output", "/dev/stdout"}, cppError(intMap),
                       "function: \"" + intMap + "\"\n      location: \"x.cc:3\"\n"
                       "  signature: \"Invalid read\\nstd::map<T>::f (x.cc:LINE)\\n\"");
  passed &= runCliTest("CLI C++ CSV Signature", {"-k", "--csv-output", "/dev/stdout"}, cppError(intMap),
                       ",\"" + intMap + "\",\"Invalid read\nstd::map<T>::f (x.cc:LINE)\n\"");
  std::ofstream(kindBaseline) << cppError(less) << cppError(intMap);
  std::ofstream(kindTarget) << cppError(lessEqual) << cppError(shift) << cppError(longMap);
  passed &= runCliTest("CLI Diff C++ Signatures", {"-k", "--diff", kindBaseline, kindTarget},
                       "", "New Errors: 2\nFixed Errors: 1\n");

  const std::string depthLog =
      "==1== Invalid read of size 4\n==1==    at 0x1: f (a.c:1)\n==1==    by 0x2: g (a.c:2)\n==1== \n"
      "==1== Invalid read of size 4\n==1==    at 0x1: f (a.c:1)\n==1==    by 0x3: h (a.c:3)\n==1== \n";
  passed &= runCliTest("CLI Unique Depth 1", {"-k", "--unique", "-d", "1"}, depthLog, "g (a.c:2)", 0, "h (a.c:3)");
  passed &= runCliTest("CLI Unique Depth 2", {"-k", "--unique", "-d", "2"}, depthLog, "h (a.c:3)");
  const std::string sameError = "==1== Invalid read of size 4\n==1==    at 0x1: f (a.c:1)\n==1== \n";
  passed &= runCliTest("CLI Depth Alone Keeps Repetitions", {"-k", "-d", "1"}, sameError + sameError,
                       "f (a.c:1)\n\n==1== Invalid read of size 4\n==1==    f (a.c:1)");
  passed &= runCliTest("CLI Unique Threads", {"-k", "--unique"},
                       "==1== Thread 2:\n" + sameError + "==1== Thread 3:\n" + sameError, "Thread 2:", 0, "Thread 3:");
  // The stacks of other threads do not make another error of it, and DRD does not always have one.
  const auto drdRace = [](const std::string& other) {
    return "==1== Conflicting load by thread 3 at 0x10 size 4\n==1==    at 0x1: f (a.c:1)\n"
           "==1== Other segment start (thread 2)\n==1==    at 0x2: " + other + "\n"
           "==1== Other segment end (thread 2)\n"
           "==1==    (thread finished, call stack no longer available)\n==1== \n";
  };
  passed &= runCliTest("CLI Unique DRD Race", {"-k", "-p", "--unique", "-d", "9", "--detailed-json"},
                       drdRace("g (a.c:2)") + drdRace("h (a.c:3)"), "Unique Blocks:   1\n", 0, "\"thread finished");

  const std::string signalHead =
      "==1== Process terminating with default action of signal 11 (SIGSEGV)\n"
      "==1==  Access not within mapped region at address 0x0\n"
      "==1==    at 0x1: malloc (vg_replace_malloc.c:42)\n";
  const std::string signalA = signalHead + "==1==    by 0x2: first (a.c:5)\n";
  const std::string signalB = signalHead + "==1==    by 0x3: second (a.c:9)\n";
  passed &= runCliTest("CLI Unique Signal Frames", {"-k", "--unique", "--depth", "1", "--json"},
                       signalA + signalB, "(SIGSEGV)\\nsecond (a.c:LINE)\\n\"");
  std::ofstream(kindBaseline) << signalA;
  std::ofstream(kindTarget) << signalB;
  passed &= runCliTest("CLI Diff Signal Frames", {"-k", "--depth", "1", "--diff", kindBaseline, kindTarget},
                       "", "New Errors: 1\nFixed Errors: 1\n");
  std::filesystem::remove(kindBaseline);
  std::filesystem::remove(kindTarget);

  const std::string addressLog =
      "==12345== Invalid read of size 4\n==12345==    at 0x4005B6: f (f.c:1)\n";
  passed &= runCliTest("CLI Verbose Addresses", {"-k", "-v"}, addressLog + "==12345== \n",
                       addressLog + "\n", 0, "\n==12345== \n");
  passed &= runCliTest("CLI Verbose JSON Address", {"-k", "-v", "--detailed-json"}, addressLog,
                       "\"address\":\"0x4005B6\"");
  passed &= runCliTest("CLI Default Addresses", {"-k"}, addressLog, "f (f.c:1)", 0, "0x4005B6");
  passed &= runCliTest("CLI JSON Of An Error Without Details", {"-k", "--detailed-json"},
                       "ERROR: AddressSanitizer: double-free\n",
                       R"("signature":"double-free\n","errorType":"double-free"})");
  passed &= runCliTest("CLI Default JSON Address", {"-k", "--detailed-json"}, addressLog, "\"address\":\"\"");

  const std::string verboseConfig = "cli_invocations_verbose.json";
  std::string optionOutput;
  std::string configOutput;
  std::ofstream(verboseConfig) << R"({"verbose":true})";
  passed &= runCliTest("CLI Verbose Option Output", {"-k", "-v"}, addressLog, addressLog, 0, "DEBUG:",
                       true, &optionOutput);
  passed &= runCliTest("CLI Verbose Config", {"-k", "--config", verboseConfig}, addressLog, addressLog,
                       0, "DEBUG:", true, &configOutput);
  if (configOutput != optionOutput) {
    std::cerr << "FAIL: CLI Verbose Config differs from -v\n" << configOutput << "vs\n" << optionOutput << "\n";
    passed = false;
  }
  std::ofstream(verboseConfig) << R"({"verbose":true,"scrubRaw":true})";
  passed &= runCliTest("CLI Conflicting Verbose Config", {"-k", "--config", verboseConfig}, addressLog,
                       "verbose and scrubRaw cannot both be true. Remove scrubRaw", 1, "0x4005B6");
  std::filesystem::remove(verboseConfig);

  const std::string marker = "Successfully downloaded debug info\n";
  const std::string trimmed =
      "==12345== Invalid read of size 4\n==12345==    at 0x1: trimmed (f.c:1)\n";
  const std::string keptFirst =
      "==12345== Invalid read of size 4\n==12345==    at 0x1: keptFirst (f.c:2)\n";
  const std::string keptSecond =
      "==12345== Invalid read of size 4\n==12345==    at 0x1: keptSecond (f.c:3)\n";
  const std::string markedLog = trimmed + trimmed + marker + trimmed + marker + keptFirst;
  const std::string firstMarkedFile = "cli_invocations_trim_first.log";
  const std::string secondMarkedFile = "cli_invocations_trim_second.log";
  const std::string trimConfig = "cli_invocations_trim_config.json";
  std::ofstream(firstMarkedFile) << markedLog;
  std::ofstream(secondMarkedFile) << "==12345== Thread 2:\n" << trimmed << marker << keptSecond;
  std::ofstream(trimConfig) << R"({"jobs": 4})";
  passed &= runCliTest("CLI Thread Above Marker", {"--include-thread", "2", secondMarkedFile, "-"},
                       "==1== Thread 2:\n" + marker + "==1== Invalid read of size 4\n==1==    at 0x1: piped (f.c:4)\n",
                       "==12345==    keptSecond (f.c:3)\n\n==1== Invalid read of size 4\n==1==    piped (f.c:4)\n");
  passed &= runCliTest("CLI Thread Per Input", {"--include-thread", "1", secondMarkedFile, firstMarkedFile,
                                                secondMarkedFile, "-"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: piped (f.c:4)\n",
                       "==12345==    keptFirst (f.c:2)\n\n==12345== Invalid read of size 4\n"
                       "==12345==    piped (f.c:4)\n", 0, "keptSecond");

  passed &= runCliTest("CLI Trim File", {firstMarkedFile}, "", "keptFirst (f.c:2)", 0, "trimmed");
  passed &= runCliTest("CLI Stream Trims As Well", {"-s"}, markedLog, "keptFirst (f.c:2)", 0, "trimmed");
  passed &= runCliTest("CLI Trim Pipe", {"-v", "--config", trimConfig}, markedLog + keptSecond,
                       keptFirst + "\n" + keptSecond, 0, "trimmed");
  const std::string trimmedStats = "Lines Read:      2\nBytes Processed: " +
                                   std::to_string(keptFirst.size()) + "\nBlocks Found:    1\n";
  passed &= runCliTest("CLI Trim File Stats", {"-p", firstMarkedFile}, "", trimmedStats);
  passed &= runCliTest("CLI Trim Pipe Stats", {"-p"}, markedLog, trimmedStats);
  passed &= runCliTest("CLI Trim File And Pipe Stats", {"-p", firstMarkedFile, "-"}, markedLog,
                       "Lines Read:      4\nBytes Processed: " + std::to_string(2 * keptFirst.size()) +
                           "\nBlocks Found:    2\n");
  passed &= runCliTest("CLI Keep Debug Info", {"-k", "-p"}, markedLog, "Blocks Found:    4\n");
  passed &= runCliTest("CLI Trim Two Files", {"-v", firstMarkedFile, secondMarkedFile}, "",
                       keptFirst + "\n" + keptSecond, 0, "trimmed");

  const std::string threadWrite =
      "==12345== Invalid write of size 4\n==12345==    at 0x1: writer (f.c:4)\n";
  const std::string unmarkedThreads = keptFirst + "==12345== Thread 2:\n" + threadWrite;
  const std::string markedThreads =
      "==12345== Thread 3:\n==7== Thread 4:\n" + marker + "==12345== Thread 2:\n"
      "==12345== Thread 9 Successfully downloaded debug info:\n" + threadWrite + "==12345== \n"
      "==7== Invalid read of size 4\n==7==    at 0x1: other (f.c:5)\n==7== \n"
      "==12345== Thread 1:\n" + keptFirst;
  struct ThreadCase {
    std::string name;
    const std::string& log;
    std::vector<long> ids;
  };
  for (const ThreadCase& row : {ThreadCase{"Unmarked", unmarkedThreads, {1, 2}},
                               ThreadCase{"Marked", markedThreads, {2, 4, 1}}}) {
    std::ofstream(secondMarkedFile) << row.log;
    std::string fileOutput, pipeOutput;
    passed &= runCliTest("CLI " + row.name + " File Threads",
                         {"--config", trimConfig, "--detailed-json", "--json-array", secondMarkedFile},
                         "", "\"tid\"", 0, "", true, &fileOutput);
    passed &= runCliTest("CLI " + row.name + " Pipe Threads", {"--detailed-json", "--json-array"},
                         row.log, "\"tid\"", 0, "", true, &pipeOutput);
    const auto entries = json::Parser::parse(fileOutput);
    std::vector<long> ids;
    if (entries && entries->isArray()) {
      for (const auto& entry : entries->arrayVal) {
        const auto tid = entry.objectVal.find("tid");
        ids.push_back(tid == entry.objectVal.end() ? 0 : tid->second.numberVal);
      }
    }
    if (ids != row.ids || fileOutput != pipeOutput) {
      std::cerr << "FAIL: CLI " << row.name << " Thread IDs\nFile:\n" << fileOutput
                << "Pipe:\n" << pipeOutput << '\n';
      passed = false;
    }
  }
  std::string threadReport;
  passed &= runCliTest("CLI Filtered Thread Reports",
                       {"--include-type", "Invalid write", "--include-thread", "2",
                        "--csv-output", "/dev/stdout", "-p", "--stats-format", "json",
                        "--detailed-stats", secondMarkedFile},
                       "", ",12345,2,Invalid write of size 4,f.c,4,writer,", 0, "Invalid read",
                       true, &threadReport);
  if (!threadReport.contains(R"("errorCountsByTid":{"2":1})")) {
    std::cerr << "FAIL: CLI Filtered Thread Statistics\n" << threadReport << '\n';
    passed = false;
  }

  std::ofstream(secondMarkedFile) << trimmed << "Successfully downloaded debug info";
  passed &= runCliTest("CLI Final Marker Without Newline", {secondMarkedFile}, "", "", 0,
                       "trimmed");

  const std::string invalidBlock = "==0== Invalid read of size 4\n==0==    at 0x1: invalid (f.c:4)\n";
  passed &= runCliTest("CLI Trim Pipe Strict Error", {"--strict", "--config", trimConfig},
                       markedLog + invalidBlock, "keptFirst (f.c:2)", 1, "trimmed");
  passed &= runCliTest("CLI Trim Pipe Long Line", {},
                       markedLog + keptSecond + std::string(1024 * 1024 + 1, 'x') + '\n',
                       "keptFirst (f.c:2)", 1, "keptSecond");
  std::ofstream(secondMarkedFile) << marker << invalidBlock;
  passed &= runCliTest("CLI Strict Line In Second File",
                       {"--strict", "--config", trimConfig, firstMarkedFile, secondMarkedFile},
                       "", "Strict mode requires an error type and a nonzero PID (entry starts at line 2)\n", 1);
  passed &= runCliTest("CLI Long Line After Marker", {firstMarkedFile, "-"},
                       trimmed + marker + std::string(1024 * 1024 + 1, 'x'),
                       "Line too long (max 1048576 bytes) at line 4\n", 1);
  passed &= runCliTest("CLI Longest Line", {}, std::string(1024 * 1024, 'x') + '\n' + keptSecond, "keptSecond");

  std::string largeLog;
  for (int i = 0; i < 1500; ++i) {
    largeLog += keptFirst;
  }
  passed &= runCliTest("CLI Large Unmarked Pipe", {"-s", "-p", "-o", firstMarkedFile}, largeLog,
                       "Blocks Found:    1500\n");
  passed &= runCliTest("CLI Large Unmarked File", {"-p", firstMarkedFile}, "",
                       "Blocks Found:    1500\n");

  std::ofstream(trimConfig) << R"({"markers":["Config marker"]})";
  passed &= runCliTest("CLI Config Marker Replaces Default", {"--config", trimConfig},
                       trimmed + "Config marker\n" + keptFirst + marker + keptSecond,
                       "keptFirst (f.c:2)", 0, "trimmed");
  passed &= runCliTest("CLI Marker Combines With Config", {"--config", trimConfig, "-m", "CLI marker"},
                       trimmed + "Config marker\n" + keptFirst + "CLI marker\n" + keptSecond,
                       "keptSecond (f.c:3)", 0, "keptFirst");
  passed &= runCliTest("CLI Marker Keeps Config Marker", {"-m", "CLI marker", "--config", trimConfig},
                       trimmed + "CLI marker\n" + keptFirst + "Config marker\n" + keptSecond,
                       "keptSecond (f.c:3)", 0, "keptFirst");
  std::ofstream(trimConfig) << R"({"trim":false})";
  passed &= runCliTest("CLI Config Disables Trimming", {"--config", trimConfig}, markedLog,
                       "trimmed (f.c:1)");

  std::filesystem::remove(firstMarkedFile);
  std::filesystem::remove(secondMarkedFile);
  std::filesystem::remove(trimConfig);

  const std::string progressFile = "cli_invocations_progress_with_a_name_that_is_long.log"; // complete outside a terminal
  {
    std::ofstream out(progressFile);
    const std::string line(1023, 'x');
    for (int i = 0; i < 3072; ++i)
      out << line << '\n' << (i == 2047 ? marker : "");
  }
  const std::string progressPrefix = "Processing " + progressFile + ": ";
  passed &= runCliTest("CLI File Progress", {"-k", "-p", progressFile}, "",
                       progressPrefix + "33% (1/3 MB)\n" + progressPrefix + "66% (2/3 MB)\n" +
                       progressPrefix + "100% (3/3 MB)\n", 0, "100% (3/3 MB)\n" + progressPrefix);
  passed &= runCliTest("CLI Trimmed File Progress", {"-p", progressFile}, "", progressPrefix + "100% (1/1 MB)\n", 0, "/3 MB");
  passed &= runCliTest("CLI Trimmed Pipe Progress", {"-p"},
                       std::string(1'000'000, 'x') + '\n' + std::string(100'000, 'x') + '\n' + marker,
                       "Processing -: 1 MB\nProcessing -: 1 MB\n");
  passed &= runCliTest("CLI Error Below Progress", {"-k", "-p"},
                       std::string(1'000'000, 'x') + '\n' + std::string(100'000, 'x') + "\n==1== Invalid read\n==1==    at 0x1: f (a.c:3)\n",
                       "Processing -: 1 MB\n==1== Invalid read\n==1==    f (a.c:3)\n\nProcessing -: 1 MB\n");
  passed &= runCliTest("CLI Progress Line Ends Before An Error", {"-p", "--strict"}, "==0== Invalid read\n==0==    at 0x1: f (a.c:3)\n",
                       "Processing -: 0 MB\nError processing file -: Strict mode", 1);
  std::filesystem::remove(progressFile);

  const std::string duplicateLog =
      "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n"
      "==12345== Invalid read of size 4\n==12345==    by 0x2: f (f.c:1)\n";
  for (const std::vector<std::string>& args : {std::vector<std::string>{"-k", "--unique"},
                                               {"-k", "-v", "--unique"}}) {
    std::string output;
    passed &= runCliTest("CLI Unique Addresses", args, duplicateLog, "Invalid read of size 4",
                         0, "", true, &output);
    if (output.find("Invalid read of size 4") != output.rfind("Invalid read of size 4")) {
      std::cerr << "FAIL: CLI Unique Addresses kept duplicates\n" << output << "\n";
      passed = false;
    }
  }
  const std::string vgpreloadLeaks =
      "==12345== 40 bytes in 1 blocks are definitely lost in loss record 1 of 2\n"
      "==12345==    at 0x1: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)\n"
      "==12345==    by 0x2: leakA (a.c:5)\n"
      "==12345== 80 bytes in 2 blocks are definitely lost in loss record 2 of 2\n"
      "==12345==    at 0x1: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)\n"
      "==12345==    by 0x3: leakB (b.c:9)\n";
  passed &= runCliTest("CLI Unique Preload Leaks", {"-k", "--unique"}, vgpreloadLeaks, "leakB");

  const std::string suppressionFile = "cli_invocations.supp";
  std::ofstream(suppressionFile) << R"({
   target_leak
   Memcheck:Leak
   match-leak-kinds: definite
   fun:ma?loc
   fun:target
}
{
   target_write
   Memcheck:Addr4
   obj:*/libbad.so.?
   ...
   src:guard.c
}
)";
  const std::string differentLeak =
      "==12345== 40 bytes in 1 blocks are definitely lost in loss record 1 of 2\n"
      "==12345==    at 0x1: malloc (vg_replace_malloc.c:431)\n"
      "==12345==    by 0x2: allocation_site (t.c:5)\n"
      "==12345==    by 0x3: target (t.c:6)\n";
  const std::string targetLeak =
      "==12345== 80 bytes in 1 blocks are definitely lost in loss record 2 of 2\n"
      "==12345==    at 0x1: malloc (vg_replace_malloc.c:431)\n"
      "==12345==    by 0x2: target (t.c:7)\n"
      "==12345==    by 0x3: suppress_leak (t.c:8)\n";
  const std::string unrelatedRead =
      "==12345== Invalid read of size 4\n==12345==    at 0x1: target (t.c:3)\n";
  passed &= runCliTest("CLI Suppression Leaves Other Kinds Unchanged",
                       {"-k", "-v", "--suppressions", suppressionFile}, unrelatedRead + "==12345== \n",
                       unrelatedRead + "\n");
  passed &= runCliTest("CLI Suppression Matches Ordered Stack Prefix",
                       {"-k", "--suppressions", suppressionFile}, differentLeak + targetLeak,
                       "allocation_site (t.c:5)", 0, "suppress_leak");

  const std::string secondaryStack =
      "==12345== Invalid write of size 4\n"
      "==12345==    at 0x1: access (in /lib/libbad.so.1)\n"
      "==12345==  Address 0x3 is 0 bytes after a block of size 8 alloc'd\n"
      "==12345==    at 0x2: guard (guard.c:9)\n";
  const std::string targetWrites =
      "==12345== Invalid write of size 4\n"
      "==12345==    at 0x1: suppress_write (in /lib/libbad.so.1)\n"
      "==12345==    by 0x2: guard (guard.c:9)\n"
      "==12345== Invalid write of size 4\n"
      "==12345==    at 0x1: suppress_write (in /lib/libbad.so.2)\n"
      "==12345==    by 0x2: intermediate (t.c:6)\n"
      "==12345==    by 0x3: guard (guard.c:9)\n";
  for (const auto& args : {std::vector<std::string>{"-k", "--suppressions", suppressionFile},
                           std::vector<std::string>{"-k", "-v", "--suppressions", suppressionFile}}) {
    passed &= runCliTest("CLI Suppression Stops at First Stack", args,
                         secondaryStack + targetWrites, "0 bytes after a block", 0, "suppress_write");
  }

  const std::string suppressionConfig = "cli_invocations_suppression_config.json";
  std::ofstream(suppressionConfig) << "{}";
  std::ofstream(suppressionFile, std::ios::app) << "{\ninvalid_rule\nMemcheck:Invalid\n}\n";
  const std::string suppressionWarning = "Warning: Invalid suppression: invalid_rule (" + suppressionFile + ":";
  std::string suppressionOutput;
  passed &= runCliTest("CLI Config With Suppressions",
                       {"-k", "--config", suppressionConfig, "--suppressions", suppressionFile},
                       differentLeak + targetLeak,
                       "allocation_site (t.c:5)", 0, "suppress_leak", true, &suppressionOutput);
  const auto warning = suppressionOutput.find(suppressionWarning);
  if (warning == std::string::npos || warning != suppressionOutput.rfind(suppressionWarning)) {
    std::cerr << "FAIL: CLI Config With Suppressions must warn once\n" << suppressionOutput;
    passed = false;
  }
  std::filesystem::remove(suppressionConfig);

  // Whoever wrote a rule that hides nothing has to find it.
  const std::string rules = "cli_rules.supp";
  std::ofstream(rules) << "{\nopen\nMemcheck:Leak\nfun:f\n{\ngood\nMemcheck:Addr4\nfun:target\n}\n}\n"
                          "\n# comment\n{\nbad\nMemcheck:Invalid\nfun:f\n}\n{\nlast\nMemcheck:Leak\n";
  passed &= runCliTest("CLI Faulty Suppressions", {"-k", "--suppressions", rules}, unrelatedRead,
                       "Warning: Suppression without '}' (cli_rules.supp:1)\n"
                       "Warning: '}' without a suppression (cli_rules.supp:10)\n"
                       "Warning: Invalid suppression: bad (cli_rules.supp:13)\n"
                       "Warning: Suppression without '}' (cli_rules.supp:18)\n", 0, "Invalid read");
  std::ofstream(rules) << "{\nleak\nMemcheck:Leak\nfun:g\n}\n";
  passed &= runCliTest("CLI Memcheck Rule and LeakSanitizer", {"-k", "--suppressions", rules},
                       "==1==ERROR: LeakSanitizer: detected memory leaks\n\n"
                       "Direct leak of 8 byte(s) in 1 object(s) allocated from:\n    #0 0x1 in g /src/a.c:3:5\n\n",
                       "    #0 0xADDR in g /src/a.c:3:5\n");
  std::filesystem::remove(rules);
  for (const auto& [option, key] : std::vector<std::array<std::string, 2>>{
           {"--exclude-stack", "exclude.stack"}, {"--include-stack", "include.stack"},
           {"--exclude-type-rx", "exclude.typesRegex"}, {"--include-type-rx", "include.typesRegex"},
           {"--exclude-function-rx", "exclude.functionsRegex"}, {"--include-function-rx", "include.functionsRegex"}}) {
    passed &= runCliTest("CLI Faulty Pattern of " + option, {option, "good", option, "bad["}, "",
                         "Invalid regex 'bad[' (" + option + ", " + key + "): ", 1);
  }
  // A search needs no ".*" at the start, but there it can also be part of a longer expression.
  for (const char* pattern : {".*load \\(p", ".*?load", ".*{1}load", ".*nosuch|load", ".*"}) {
    passed &= runCliTest(std::string("CLI Pattern ") + pattern, {"-k", "--json", "--exclude-stack", pattern},
                         "==1== Invalid read of size 4\n==1==    at 0x1: load (p.c:1)\n", "", 0, "record");
  }
  // This takes minutes when the search begins again at every place of a line.
  std::string longLines = "==1== Invalid read\n";
  for (int i = 0; i < 200; ++i) longLines += "==1==    at 0x1: " + std::string(8000, 'n') + " (a.c:1)\n";
  passed &= runCliTest("CLI Pattern And Long Lines", {"-k", "--json", "--exclude-stack", ".*load.*"},
                       longLines + "==1==    by 0x2: load (p.c:1)\n", "", 0, "record");
  passed &= runCliTest("CLI Pattern Without A Match", {"-k", "--json", "--exclude-stack", ".*nosuch.*"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: load (p.c:1)\n", "record");

  const std::string readAt = "==1== Invalid read of size 4\n==1==    at 0x1: ";
  const std::string shortSource = readAt + "f (m.c:3)\n";
  const std::string fullSource = readAt + "f (/d/m.c:3)\n";
  const std::string bothSources = shortSource + fullSource;
  const std::string withColumn = readAt + "f (/d/m.c:3:30)\n";
  const std::string mangled = readAt + "_Z1fPi (m.c:3)\n";
  const std::string demangled = readAt + "f(int*) (m.c:3)\n";
  struct SuppressionCase {
    std::string pattern;
    std::string log;
    bool suppressed;
  };
  const SuppressionCase suppressionCases[] = {
      {"src:m.c", bothSources, true},
      {"src:m.c:3", bothSources, true},
      {"src:*.c", bothSources, true},
      {"src:m.?", bothSources, true},
      {"src:m.c:*", bothSources, true},
      {"src:*", bothSources, true},
      {"src:./m.c", shortSource, false},
      {"src:./m.c", fullSource, false},
      {"src:*/m.c", shortSource, false},
      {"src:*/m.c", fullSource, false},
      {"src:m.c:30", shortSource, false},
      {"src:m.c:30", fullSource, false},
      {"src:m.c:*", readAt + "f (m.c)\n", false},
      {"src:/d/m.c", fullSource, true},
      {"src:/d/m.c:3", withColumn, true},
      {"src:*.c:3", withColumn, true},
      {"src:*.c:30", withColumn, false},
      {"src:*.c:3:*", withColumn, false},
      {"src:/d/m.c:3:30", withColumn, false},
      {"src:*", readAt + "f (in /d/m.c)\n", false},
      {"src:*", readAt + "???\n", false},
      {"src:*", readAt + "f (/d/:3)\n", false},
      {"fun:_Z1fPi", mangled + demangled, true},
      {"fun:_Z1fPi", readAt + "f(int) (m.c:3)\n", false},
      {"fun:_Z1f*", mangled, true},
      {"fun:_Z1f*", demangled, false},
      {"fun:_Z1fP?", mangled, true},
      {"fun:_Zbad_name", readAt + "_Zbad_name (m.c:3)\n", true},
      {"fun:f*", readAt + "f (m.c:3)\n", true},
      {"src:*.c", maxErrWrite8, false},
      {"src:*.c", targetLeak, false},
      {"...\nsrc:*.c", secondaryStack, false},
      {"fun:f\nfun:g\n...\nfun:g", // the second g has to stand below the first
       readAt + "f (m.c:3)\n==1==    by 0x2: g (m.c:9)\n==1==    by 0x3: main (m.c:20)\n", false},
  };
  for (const auto& [pattern, log, suppressed] : suppressionCases) {
    std::ofstream(suppressionFile) << "{\nrule\nMemcheck:Addr4\n" << pattern << "\n}\n";
    const auto headline = log.substr(0, log.find('\n'));
    for (const auto& args : {std::vector<std::string>{"-k", "--suppressions", suppressionFile},
                             std::vector<std::string>{"-k", "-v", "--suppressions", suppressionFile}}) {
      passed &= runCliTest("CLI Suppression " + pattern, args, log,
                           suppressed ? "" : headline, 0, suppressed ? headline : "");
    }
  }
  std::filesystem::remove(suppressionFile);
  passed &= runCliTest("CLI Missing Suppression File", {"--suppressions", suppressionFile}, "",
                       "Could not open suppression file: " + suppressionFile + ": No such file or directory\n", 1);
  passed &= runCliTest("CLI Unreadable Suppression File", {"--suppressions", "."}, "",
                       "Could not read suppression file: .: Is a directory\n", 1);

  const std::string invalidFree =
      "==12345== Invalid free() / delete / delete[] / realloc()\n"
      "==12345==    at 0x1: free (vg_replace_malloc.c:872)\n"
      "==12345==    by 0x2: twice (t.c:7)\n";
  passed &= runCliTest("CLI CSV Caller", {"-k", "--csv-output", "/dev/stdout"}, invalidFree,
                       ",t.c,7,twice,");
  passed &= runCliTest("CLI Annotation Caller", {"-k", "--github-actions"}, invalidFree,
                       "::error file=t.c,line=7,");
  passed &= runCliTest("CLI Verbose Function Filter", {"-k", "-v", "--exclude-function", "f"},
                       addressLog, "", 0, "Invalid read");
  passed &= runCliTest("CLI Sanitizer Option Without Valgrind", {"-k", "--sanitizer", "asan"},
                       "==1== Invalid read\n==1==    at 0x1: f (f.c:1)\n", "", 0, "Invalid read");
  passed &= runCliTest("CLI Verbose ASan", {"-k", "-v", "--sanitizer", "asan"},
                       "==12345==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\n"
                       "    #0 0x5678 in f f.c:1\n",
                       "    #0 0x5678 in f f.c:1\n");

  const std::string valgrindPaths =
      "==1== Invalid read of size 4\r\n"
      "==1==    at 0x1: main (a (2).cpp:5)\r\n"
      "==1==  in frame #1, created by f (a.c:3)\r\n"
      "==1==   by 0x2: f (in /d (1)/l (1).so)\r\n"
      "==1==    by 0x3: f(int (*)(char)) (a.c:3) \r\n";
  passed &= runCliTest("CLI Valgrind Paths", {"-k", "-v", "--detailed-json"}, valgrindPaths,
                       "\"frames\":[{\"address\":\"0x1\",\"function\":\"main\",\"location\":\"a (2).cpp:5\"},"
                       "{\"address\":\"0x2\",\"function\":\"f\",\"location\":\"in /d (1)/l (1).so\"},"
                       "{\"address\":\"0x3\",\"function\":\"f(int (*)(char))\",\"location\":\"a.c:3\"}]");
  passed &= runCliTest("CLI Valgrind Note In Trace", {"-k", "--detailed-json"}, valgrindPaths,
                       "\"stackTrace\":[\"main (a (2).cpp:5)\",\"in frame #1, created by f (a.c:3)\"",
                       0, "\"function\":\"in frame");
  passed &= runCliTest("CLI Valgrind Path Colors", {"-k", "--color=always"}, valgrindPaths,
                       "\033[32m==1==    main (a (2).cpp:5)\r\033[0m\n"
                       "==1==  in frame #1, created by f (a.c:3)\r\n"
                       "\033[32m==1==   f (in /d (1)/l (1).so)\r\033[0m");
  passed &= runCliTest("CLI Valgrind Path Annotation", {"-k", "--github-actions"}, valgrindPaths,
                       "::error file=a (2).cpp,line=5,");
  // A compiler that ran in a build folder, below this one or beside it
  const std::string besideThis = "../" + std::filesystem::current_path().filename().string();
  std::ofstream("cli_annotated.c") << "int x;\n";
  for (const auto& [written, file] : std::vector<std::pair<std::string, std::string>>{
           {"../../src/a.c", "src/a.c"}, {"/job/build/../src/a.c", "/job/src/a.c"}, {"./a.c", "a.c"},
           {besideThis + "/cli_annotated.c", "cli_annotated.c"}, {"./" + besideThis + "/cli_annotated.c", "cli_annotated.c"},
           {besideThis + "/gone.c", besideThis.substr(3) + "/gone.c"}}) {
    passed &= runCliTest("CLI Annotation For " + written, {"-k", "--github-actions"},
                         "==1== Invalid read\n==1==    at 0x1: f (" + written + ":3)\n", "::error file=" + file + ",line=3,");
  }
  std::filesystem::remove("cli_annotated.c");
  std::ofstream("a (2).cpp") << "\n\n\n\nint main() {}\n  ::error::code()\r\n";
  passed &= runCliTest("CLI Valgrind Path Context", {"-k", "--context", "1"}, valgrindPaths,
                       "  > Context:\n    \n  > int main() {}\n      ::error::code()\n");
  passed &= runCliTest("CLI GitHub Source Context", {"-k", "--github-actions", "--context", "1"},
                       valgrindPaths, "int main() {}\n      |::error::code()\n");
  std::filesystem::remove("a (2).cpp");
  passed &= runCliTest("CLI Valgrind Unmatched Parenthesis", {"-k", "-v", "--detailed-json"},
                       "==1== Invalid read\n==1==    at 0x1: f (a.c:3))\n",
                       "{\"address\":\"0x1\",\"function\":\"f (a.c:3))\"}");

  const std::string asanPaths =
      "==2==ERROR: AddressSanitizer: SEGV\r\n"
      "    #0 0x3 in main /d/my dir (1)/a file.cpp:13:4\r\n"
      "    #1 0x4 in g (/d (1)/app+0x20) (BuildId: b8a42410)\r\n"
      "    #2 0x5  (/d (1)/other app+0x30)\r\n"
      "    #3 0x6 in h (lib/relative.so+0x40)\r\n"
      "    #4 0x7 in S<(sizeof(int) / 4)>::f() /d (1)/a file.cpp:9\r\n";
  passed &= runCliTest("CLI ASan Path Filters",
                       {"-k", "--include-function-rx", "^main$", "--include-source", "/d/my dir (1)",
                        "--detailed-json"}, asanPaths,
                       "\"function\":\"main\",\"location\":\"/d/my dir (1)/a file.cpp:13:4\"");
  const std::vector<std::string> asanJson{"-k", "-v", "--detailed-json"};
  std::string crlfJson, lfJson;
  passed &= runCliTest("CLI ASan Module Paths", asanJson, asanPaths,
                       "{\"address\":\"0x4\",\"function\":\"g\",\"location\":\"in /d (1)/app\"},"
                       "{\"address\":\"0x5\",\"location\":\"in /d (1)/other app\"},"
                       "{\"address\":\"0x6\",\"function\":\"h\",\"location\":\"in lib/relative.so\"}",
                       0, "", true, &crlfJson);
  std::string lfPaths = asanPaths;
  std::erase(lfPaths, '\r');
  passed &= runCliTest("CLI ASan Paths with LF", asanJson, lfPaths, "\"signature\":", 0, "", true, &lfJson);
  auto crlfEntry = json::Parser::parse(crlfJson);
  auto lfEntry = json::Parser::parse(lfJson);
  if (crlfEntry) crlfEntry->objectVal.erase("raw"); // Raw text keeps the input's line endings.
  if (lfEntry) lfEntry->objectVal.erase("raw");
  if (!crlfEntry || crlfEntry != lfEntry) {
    std::cerr << "FAIL: CLI ASan line endings changed the parsed entry\n" << crlfJson << lfJson;
    passed = false;
  }
  passed &= runCliTest("CLI ASan Relative Module with Build ID", asanJson,
                       "==2==ERROR: AddressSanitizer: SEGV\n    #0 0x111 in g (libg.so+0x20) (BuildId: aaaa)\n",
                       "\"function\":\"g\",\"location\":\"in libg.so\"");
  passed &= runCliTest("CLI ASan Path CSV", {"-k", "--csv-output", "/dev/stdout"}, asanPaths,
                       ",/d/my dir (1)/a file.cpp,13,main,");
  passed &= runCliTest("CLI ASan Division In Function", {"-k", "--yaml-output", "/dev/stdout"},
                       asanPaths, "function: \"S<(sizeof(int) / 4)>::f()\"\n"
                                  "      location: \"/d (1)/a file.cpp:9\"");

  const std::string sourceFile = "cli_invocations_source.c";
  const std::string asanLog =
      "=================================================================\n"
      "==7==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\n"
      "    #0 0x5678 in f " + sourceFile + ":5:10\n";
  passed &= runCliTest("CLI Trim Pipe Starts Over", {},
                       asanLog + marker + "==5== Error\n==5==    at 0x1: f (f.c:1)\n", "==5== Error\n", 0, "heap-buffer-overflow");
  passed &= runCliTest("CLI Auto ASan CSV", {"-k", "--csv-output", "/dev/stdout"}, asanLog,
                       ",7,,heap-buffer-overflow," + sourceFile + ",5,f,", 0, "ADDRR");
  passed &= runCliTest("CLI Auto ASan Annotation", {"-k", "--github-actions"}, asanLog,
                       "::error file=" + sourceFile + ",line=5,", 0, "UnknownAsanError");
  std::ofstream(sourceFile) << "\n\n\n\nint f(void) { return 0; }\n";
  passed &= runCliTest("CLI Auto ASan Context", {"-k", "--context", "1"}, asanLog,
                       "int f(void) { return 0; }");

  const std::string asanDoubleFreeA =
      "=================================================================\n"
      "==7==ERROR: AddressSanitizer: attempting double-free on 0x602000000010 in thread T0:\n"
      "    #0 0x7fbf2a12ae91  (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)\n"
      "    #1 0x7fbf2a12e421 in operator delete(void*, unsigned long) (/usr/lib/libasan.so.8+0x12e421) (BuildId: b8a42410)\n"
      "    #2 0x55efa68632b3 in f(int, char*) " + sourceFile + ":5\n"
      "    #3 0x55efa68632b9 in (anonymous namespace)::g() (/x/app+0x22b9)\n"
      "    #4 0x7fbf298278b8 in __libc_start_main (/usr/lib/libc.so.6+0x278b8) (BuildId: 122fad69)\n"
      "SUMMARY: AddressSanitizer: double-free " + sourceFile + ":5 in f(int, char*)\n";
  const std::string asanBadFreeB =
      "=================================================================\n"
      "==8==ERROR: AddressSanitizer: attempting free on address which was not malloc()-ed: 0x7b61b2be0011 in thread T0\n"
      "    #0 0x7fbf2a12ae91  (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)\n"
      "    #1 0x7fbf2a12e421 in operator delete(void*, unsigned long) (/usr/lib/libasan.so.8+0x12e421) (BuildId: b8a42410)\n"
      "    #2 0x55efa68632c4 in g(void*) src/other.c:9\n"
      "SUMMARY: AddressSanitizer: bad-free src/other.c:9 in g(void*)\n";
  passed &= runCliTest("CLI Real ASan JSON Frames", {"-k", "--detailed-json"}, asanDoubleFreeA,
                       "\"function\":\"__libc_start_main\",\"location\":\"in /usr/lib/libc.so.6\"",
                       0, "\"location\":\"122fad69)\"");
  passed &= runCliTest("CLI Real ASan JSON Anonymous Namespace", {"-k", "--detailed-json"},
                       asanDoubleFreeA,
                       "\"function\":\"(anonymous namespace)::g()\",\"location\":\"in /x/app\"");
  passed &= runCliTest("CLI Real ASan JSON Nameless Frame", {"-k", "--detailed-json"},
                       asanDoubleFreeA,
                       "{\"address\":\"0xADDR\",\"location\":\"in /usr/lib/libasan.so.8\"}", 0,
                       "\"location\":\"b8a42410)\"");
  passed &= runCliTest("CLI Real ASan CSV Primary", {"-k", "--csv-output", "/dev/stdout"},
                       asanDoubleFreeA, ",7,0,double-free," + sourceFile + ",5,\"f(int, char*)\",", 0,
                       ",in /usr/lib/libasan");
  passed &= runCliTest("CLI Real ASan Annotation Primary", {"-k", "--github-actions"},
                       asanDoubleFreeA,
                       "::error file=" + sourceFile + ",line=5,title=double-free::", 0,
                       "title=attempting");
  passed &= runCliTest("CLI Real ASan Context Primary", {"-k", "--context", "1"}, asanDoubleFreeA,
                       "int f(void) { return 0; }");
  passed &= runCliTest("CLI Real ASan Unique Skips Runtime", {"-k", "-p", "--unique"},
                       asanDoubleFreeA + asanDoubleFreeA + asanBadFreeB, "Unique Blocks:   2\n");
  passed &= runCliTest("CLI Real ASan Bad-Free Type", {"-k", "--csv-output", "/dev/stdout"},
                       asanBadFreeB, ",8,0,bad-free,src/other.c,9,g(void*),", 0, ",attempting,");
  passed &= runCliTest("CLI Unlisted Valgrind Error After ASan", {"-k", "--strict", "--detailed-json"},
                       asanBadFreeB + "==2== Unlisted Valgrind error\n==2==    at 0x1: f (m.c:1)\n",
                       "\"errorType\":\"Unlisted Valgrind error\",\"pid\":2");
  passed &= runCliTest("CLI Real ASan Color Nameless Frame", {"-k", "--color=always"},
                       asanDoubleFreeA,
                       "\033[32m    #0 0xADDR  (/usr/lib/libasan.so.8+0x12ae91) (BuildId: b8a42410)\033[0m");
  std::filesystem::remove(sourceFile);

  const std::string strippedFrames =
      "==7==ERROR: AddressSanitizer: SEGV\n    #0 0x111 (/app+0x10)\n"
      "==8==ERROR: AddressSanitizer: SEGV\n    #0 0x222 (/app+0x20)\n"
      "==9==ERROR: AddressSanitizer: SEGV\n    #0 0x333 (/app+0x10)\n    #1 0x444 in f (/app+0x30)\n";
  passed &= runCliTest("CLI ASan Module Offsets", {"-k"}, strippedFrames,
                       "    #0 0xADDR (/app+0x10)\n    #1 0xADDR in f (/app+0xADDR)\n");
  for (const auto& args : {std::vector<std::string>{"-k", "--unique", "--json"},
                           std::vector<std::string>{"-k", "-v", "--unique", "--json"}}) {
    passed &= runCliTest("CLI Unique Nameless ASan Frames", args, strippedFrames,
                         "\"signature\":\"SEGV\\n(/app+0x20)\\n\"", 0, "==9==", false);
  }
  // The end of the stack decides in which frame an endless recursion stops.
  passed &= runCliTest("CLI ASan Same Place Higher Up", {"-k", "--unique", "--json"},
                       "==7==ERROR: AddressSanitizer: stack-overflow\n    #0 0x1 in rec r.c:2\n"
                       "==8==ERROR: AddressSanitizer: stack-overflow\n    #0 0x9  (/usr/lib/libasan.so.8+0x1)\n"
                       "    #1 0x1 in rec r.c:2\n", "\"signature\":\"stack-overflow\\nrec r.c:2\\n\"", 0, "==8==");

  // Each build has an ID of its own, and the same error must not look like a new one.
  const std::string oldBuild = "cli_old_build.log";
  const auto fromBuild = [](const std::string& id) {
    return "==7==ERROR: AddressSanitizer: SEGV\n    #0 0x111 in f (/app+0x10) (BuildId: " + id + ")\n" +
           "    #1 0x222  (/app+0x20) (BuildId: " + id + ")\n";
  };
  std::ofstream(oldBuild) << fromBuild("aaaa");
  for (const std::string depth : {"0", "1", "2"}) {
    passed &= runCliTest("CLI ASan Diff of Two Builds, Depth " + depth, {"-k", "-d", depth, "--diff", oldBuild, "-"},
                         fromBuild("bbbb"), "New Errors: 0\nFixed Errors: 0\n");
  }
  passed &= runCliTest("CLI ASan Text Keeps Build ID", {"-k", oldBuild}, "",
                       "    #0 0xADDR in f (/app+0xADDR) (BuildId: aaaa)\n    #1 0xADDR  (/app+0x20) (BuildId: aaaa)\n");
  // Nor must an error that a change above it moved to another line.
  const auto segvIn = [](const std::string& frame) { return "==7==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in " + frame + "\n"; };
  const std::string newBuild = "cli_new_build.log";
  const std::string twice = "==7==ERROR: AddressSanitizer: odr-violation (0x1):\n  [1] size=4 'limit' ";
  std::ofstream(oldBuild) << segvIn("f a.c:3:5") << segvIn("f a.c:9") << segvIn("g1") << twice << "a.c:1:5 in /old/app\n";
  std::ofstream(newBuild) << segvIn("f a.c:4:6") << segvIn("f a.c:10") << segvIn("f a.c:12") << segvIn("g2") << twice
                          << "a.c:2:5 in /new/app\n";
  passed &= runCliTest("CLI ASan Diff With Moved Lines", {"-k", "--json", "--diff", oldBuild, newBuild}, "",
                       "\"totalNew\": 2,\n    \"totalFixed\": 1,\n    \"totalCommon\": 3,");
  passed &= runCliTest("CLI ASan Diff With Lines Moved Back", {"-k", "--json", "--diff", newBuild, oldBuild}, "",
                       "\"totalNew\": 1,\n    \"totalFixed\": 2,\n    \"totalCommon\": 3,");
  // GCC calls every inlined lambda "operator()".
  std::ofstream(oldBuild) << segvIn("operator() a.c:3\n    #1 0x2 in first() a.c:4");
  std::ofstream(newBuild) << segvIn("operator() a.c:13\n    #1 0x2 in second() a.c:14");
  passed &= runCliTest("CLI ASan Diff Of Two Lambdas", {"-k", "--diff", oldBuild, newBuild}, "", "New Errors: 1\nFixed Errors: 1\n");
  std::filesystem::remove(newBuild);
  std::filesystem::remove(oldBuild);

  const std::string access =
      "==7==ERROR: AddressSanitizer: heap-use-after-free on address 0x1234\n"
      "READ of size 1 at 0x1234 thread T1\n"
      "    #0 0x11 in read_byte app.c:5\n";
  const std::string history =
      "0x1234 is located 0 bytes inside of 8-byte region [0x1234,0x123c)\n"
      "freed by thread T0 here:\n"
      "    #0 0x22 in release app.c:4\n"
      "previously allocated by thread T0 here:\n"
      "    #0 0x33 in make app.c:2\n"
      "Thread T1 created by T0 here:\n"
      "    #0 0x44 in main app.c:3\n"
      "SUMMARY: AddressSanitizer: heap-use-after-free app.c:5 in read_byte\n";
  passed &= runCliTest("CLI ASan Stack Labels", {"-k", "-v", "--exclude-stack", "freed by thread"},
                       access + '\n' + history + "Shadow bytes around the buggy address:\n"
                       "    #0 0x55 in stray app.c:6\n", access + history, 0, "stray");
  passed &= runCliTest("CLI ASan Without Summary", {"-k", "--strict"},
                       access + "\nShadow bytes around the buggy address:\n  0x1200: fa fa\n==7==ABORTING\nProgram output\n",
                       "    #0 0xADDR in read_byte app.c:5\n\n", 0, "0x1200");
  passed &= runCliTest("CLI ASan Without Summary And Shadow Bytes", {"-k"}, access + "\n==7==ABORTING\nProgram output\n",
                       "    #0 0xADDR in read_byte app.c:5\n\n", 0, "ABORTING");

  const std::string signalCause =
      "==7==The signal is caused by a WRITE memory access.\r\n"
      "==7==Hint: address points to the zero page.\r\n";
  const std::string signalTail =
      "AddressSanitizer can not provide additional info.\r\n"
      "SUMMARY: AddressSanitizer: SEGV app.c:7 in crash\r\n";
  const std::string signalLog =
      "==7==ERROR: AddressSanitizer: SEGV on unknown address 0x0\r\n" + signalCause +
      "    #0 0x11 in crash app.c:7\r\n\r\n"
      "==7==Register values:\r\n"
      "rax = 0x0000  rbx = 0x1234\r\n"
      " r8 = 0x5678   r9 = 0x9abc\r\n" + signalTail + "==7==ABORTING\r\n";
  passed &= runCliTest("CLI ASan Signal", {"-k", "--strict"}, signalLog,
                       signalCause + "    #0 0xADDR in crash app.c:7\r\n" + signalTail, 0, "ABORTING");
  passed &= runCliTest("CLI Verbose ASan Signal", {"-k", "-v", "--sanitizer", "asan"}, signalLog,
                       signalCause + "    #0 0x11 in crash app.c:7\r\n==7==Register values:\r\n"
                       "rax = 0x0000  rbx = 0x1234\r\n r8 = 0x5678   r9 = 0x9abc\r\n" + signalTail);

  const std::string namedSignal =
      "==app==457849==ERROR: AddressSanitizer: SEGV on unknown address 0x0\n"
      "    #0 0x11 in crash app.c:7\n";
  passed &= runCliTest("CLI Named ASan Registers", {"-k", "--strict"},
                       namedSignal + "==app==457849==Register values:\n"
                                     "rax = 0x0000  rbx = 0x1234\n" + signalTail,
                       "    #0 0xADDR in crash app.c:7\n" + signalTail, 0, "Register values:");
  const auto frameStart = namedSignal.find("    #0");
  const std::string notes = "size = 1024\nmy value = 0xADDR\nx_y = 0xADDR  z = 5\n";
  passed &= runCliTest("CLI ASan Keeps Notes and Drops a Register", {"-k", "--strict"},
                       namedSignal.substr(0, frameStart) + "    rax = 0x000000000001\n" +
                           notes + namedSignal.substr(frameStart),
                       notes + "    #0 0xADDR in crash app.c:7\n", 0, "rax =");
  passed &= runCliTest("CLI ASan Truncated Frame", {"-k", "--strict", "--detailed-json"}, namedSignal + "    #1",
                       R"("frames":[{"address":"0xADDR","function":"crash","location":"app.c:7"}])", 0, "Warning:");
  passed &= runCliTest("CLI ASan Other Escapes", {"-k", "-v"},
                       namedSignal + "\033[2K\033[31mnote\033[m\033[1;\n", "\033[2Knote\033[1;\n");
  for (const std::string prefix : {"==-1==", "==2147483648==", "==123x==", "==app==0==", "==app==12x==", ""}) {
    passed &= runCliTest("CLI Invalid ASan PID (" + prefix + ")", {"-k", "--detailed-json"},
                         prefix + "ERROR: AddressSanitizer: double-free\n",
                         "\"errorType\":\"double-free\"", 0, "\"pid\":");
  }

  // Without a SUMMARY line (print_summary=0) the headline has to give the type that the SUMMARY line names.
  const std::vector<std::pair<std::string, std::string>> headlines{
      {"attempting free on address which was not malloc()-ed: 0x1 in thread T0", "bad-free"},
      {"requested allocation size 0x4000000000000 (0x4000000001000 after adjustments", "allocation-size-too-big"},
      {"out of memory: allocator is trying to allocate 0x8000000000 bytes", "out-of-memory"},
      {"allocator is out of memory trying to allocate 0x8000000000 bytes", "out-of-memory"},
      {"specified RSS limit exceeded, currently set to soft_rss_limit_mb=300", "rss-limit-exceeded"},
      {"allocator exceeded the RSS limit", "rss-limit-exceeded"},
      {"calloc parameters overflow: count * size (-1 * 4)", "calloc-overflow"},
      {"reallocarray parameters overflow: count * size (-1 * 4)", "reallocarray-overflow"},
      {"pvalloc parameters overflow: size 0xffffffffffffffff", "pvalloc-overflow"},
      {"invalid allocation alignment: 3", "invalid-allocation-alignment"},
      {"invalid alignment requested in aligned_alloc: 3", "invalid-aligned-alloc-alignment"},
      {"invalid alignment requested in posix_memalign: 3", "invalid-posix-memalign-alignment"},
      {"attempting to call malloc_usable_size() for pointer", "bad-malloc_usable_size"},
      {"attempting to call __sanitizer_get_allocated_size() for pointer", "bad-__sanitizer_get_allocated_size"},
      {"bad parameters to __sanitizer_annotate_contiguous_container:", "bad-__sanitizer_annotate_contiguous_container"},
      {"bad parameters to __sanitizer_annotate_double_ended_contiguous_container:",
       "bad-__sanitizer_annotate_double_ended_contiguous_container"},
      {"bad parameters to __sanitizer_copy_contiguous_container_annotations:",
       "bad-__sanitizer_copy_contiguous_container_annotations"},
      {"memcpy-param-overlap: memory ranges [0x1,0x2) and [0x3, 0x4) overlap", "memcpy-param-overlap"},
      {"odr-violation (0x1):\nSUMMARY: AddressSanitizer: odr-violation: global 'g' at g.c:1:5", "odr-violation"}};
  for (const auto& [headline, type] : headlines) {
    passed &= runCliTest("CLI Sanitizer Type " + type, {"-k", "--detailed-json"},
                         "==7==ERROR: AddressSanitizer: " + headline + "\n", "\"errorType\":\"" + type + "\"");
  }
  passed &= runCliTest("CLI Writable And Executable Memory", {"-k", "--detailed-json"},
                       "==7==WARNING: AddressSanitizer: writable-executable page usage\n    #0 0x1 in mmap (/lib/libasan.so.8+0x1)\n"
                       "    #1 0x2 in map_code jit.c:5\n", R"("errorType":"w-and-x-usage","pid":7)", 0, "not read");
  passed &= runCliTest("CLI ASan Warning Without A Report", {"-k"},
                       "==7==WARNING: AddressSanitizer: memory layout is incompatible, possibly due to high-entropy ASLR.\nready\n",
                       "==7==WARNING: AddressSanitizer: memory layout is incompatible", 0, "ready");

  // A null pointer or a size says what is wrong. Other addresses change with every run.
  passed &= runCliTest("CLI Null Pointer Of Valgrind", {"-k"},
                       "==1== Invalid read of size 4\n==1==    at 0x0: ???\n==1==  Address 0x0 is not stack'd\n"
                       "==1==  Address 0xfff is not stack'd\n==1==  Address 0x1000 is not stack'd\n",
                       "==1==    ???\n==1==  Address 0x0 is not stack'd\n==1==  Address 0xfff is not stack'd\n"
                       "==1==  Address  is not stack'd\n");
  const std::string sizes = "requested allocation size 0x4000000000000 (0x4000000001000 after adjustments for alignment, "
                            "red zones etc.) exceeds maximum supported size of 0x10000000000 (thread T0)\n";
  const std::string request = "out of memory: allocator is trying to allocate 0x8000000000 bytes\n";
  for (const std::string tool : {"AddressSanitizer: ", "LeakSanitizer: "}) {
    passed &= runCliTest("CLI Sizes Of " + tool, {"-k"}, "==7==ERROR: " + tool + sizes, tool + sizes) &&
              runCliTest("CLI Requested Size Of " + tool, {"-k"}, "==7==ERROR: " + tool + request, tool + request) &&
              runCliTest("CLI Type Of " + tool, {"-k", "--detailed-json"}, "==7==ERROR: " + tool + sizes + "    #0 0x1 in f a.c:3\n",
                         R"("errorType":"allocation-size-too-big","pid":7)");
  }
  passed &= runCliTest("CLI Process Behind A Prefix", {"-k", "--detailed-json"},
                       "==5==ERROR: AddressSanitizer: SEGV on unknown address 0x1\nSUMMARY: AddressSanitizer: SEGV\n"
                       "3: ==7==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n3:\n3:     #0 0x2 in f a.c:1\n",
                       R"("pid":7)", 0, "3:");
  passed &= runCliTest("CLI Number In A Prefix", {"-k"},
                       "[ ==5==] ==7== Invalid read of size 4\n[ ==5==] ==7==    at 0x1: f (a.c:1)\n[ ==5==] ==7==\n"
                       "[ ==5==] ==8==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n",
                       "==7== Invalid read of size 4\n==7==    f (a.c:1)\n\n==8==ERROR: AddressSanitizer: SEGV", 0, "==5==");
  passed &= runCliTest("CLI Name Of The Program In A Headline", {"-k"}, // log_exe_name=1
                       "==app==7==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n", "==app==7==ERROR: AddressSanitizer: SEGV");
  passed &= runCliTest("CLI Comparison In The Line Of A Headline", {"-k"},
                       "a == b ==7==ERROR: AddressSanitizer: SEGV on unknown address 0x1\n", "==7==ERROR: AddressSanitizer: SEGV", 0, "b ==7");
  passed &= runCliTest("CLI Separator In The Line Of A Headline", {"-k"},
                       "log: '====\\n==7==ERROR: AddressSanitizer: SEGV on unknown address 0x1'\n", "==7==ERROR: AddressSanitizer: SEGV", 0, "==\\n");
  passed &= runCliTest("CLI Address Beside A Size", {"-k"}, namedSignal +
                       "Address 0x7f1234567890 is a wild pointer inside of access range of size 0x000000000008.\n",
                       "Address 0xADDR is a wild pointer inside of access range of size ");
  passed &= runCliTest("CLI Null Pointer Of A Sanitizer", {"-k"},
                       "==7==ERROR: AddressSanitizer: SEGV on unknown address 0x000000000018 (pc 0x5 bp 0x6 sp 0x7 T0)\n",
                       "unknown address 0x000000000018 (pc 0xADDR bp 0xADDR sp 0xADDR T0)\n");

  const std::string plainReports = namedSignal +
      "SUMMARY: AddressSanitizer: SEGV app.c:7 in crash\n"
      "==app==9==ERROR: LeakSanitizer: detected memory leaks\n\n"
      "Direct leak of 8 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x123 in alloc app.c:3\n\nProgram output\n";
  const std::string coloredReports =
      "\033[1;31m==app==457849==ERROR: \033[0mAddressSanitizer: \033[31mSEGV\033[m on unknown address 0x0\n"
      "    #0 \033[34m0x11\033[0m in crash \033[32mapp.c:7\033[0m\n"
      "\033[1mSUMMARY: AddressSanitizer: SEGV app.c:7 in crash\033[0m\n"
      "\033[31m==app==9==ERROR: LeakSanitizer: detected memory leaks\033[0m\n\n"
      "\033[1;31mDirect leak\033[0m of 8 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x123 in \033[1malloc\033[0m app.c:3\n\033[0m\033[m\nProgram output\n";
  for (const auto& args : {std::vector<std::string>{"-k", "--strict", "--detailed-json", "--json-array"},
                           {"-k", "-v", "--strict", "--detailed-json", "--json-array"}}) {
    std::string plain, colored;
    passed &= runCliTest("CLI Plain Sanitizer Reports", args, plainReports,
                         "\"errorType\":\"SEGV\",\"pid\":457849", 0, "Program output", true, &plain);
    passed &= runCliTest("CLI Colored Sanitizer Reports", args, coloredReports,
                         "\"errorType\":\"Direct leak\",\"pid\":9", 0, "Program output", true, &colored);
    if (plain != colored) {
      std::cerr << "FAIL: CLI sanitizer colors changed the JSON\n" << colored << '\n';
      passed = false;
    }
  }

  const std::string lsanLog =
      "=================================================================\n"
      "==9==ERROR: LeakSanitizer: detected memory leaks\n\n"
      "Direct leak of 40 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x123 in one() src/two.cpp:3\n\n"
      "Direct leak of 24 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x456 in two() src/two.cpp:4\n\n"
      "Indirect leak of 8 byte(s) in 1 object(s) allocated from:\n"
      "    #0 0x789 in two() src/two.cpp:4\n"
      "SUMMARY: AddressSanitizer: 72 byte(s) leaked in 3 allocation(s).\n";
  passed &= runCliTest("CLI LeakSanitizer Banner", {"-k", "--strict", "--max-errors", "1"}, lsanLog,
                       "==9==ERROR: LeakSanitizer: detected memory leaks\n\nDirect leak of 40 byte(s)",
                       0, "Direct leak of 24");
  passed &= runCliTest("CLI LeakSanitizer JSON", {"--strict", "--detailed-json"}, lsanLog,
                       "\"errorType\":\"Indirect leak\",\"pid\":9", 0, "detected memory leaks");
  passed &= runCliTest("CLI LeakSanitizer Text", {"-k", "--strict"}, lsanLog,
                       "    #0 0xADDR in two() src/two.cpp:4\n\n", 0, "SUMMARY");
  passed &= runCliTest("CLI Program Output After Leak", {"-k", "--strict"},
                       "==9==ERROR: LeakSanitizer: detected memory leaks\n\n"
                       "Indirect leak of 8 byte(s) in 1 object(s) allocated from:\r\n"
                       "    #0 0x789 in two() src/two.cpp:4\r\n \r\nProgram output\n",
                       "    #0 0xADDR in two() src/two.cpp:4\r\n", 0, "Program output");
  passed &= runCliTest("CLI Live ASan Report", {"-k"},
                       asanLog + "SUMMARY: AddressSanitizer: heap-buffer-overflow " + sourceFile + ":5:10 in f\n",
                       "in f " + sourceFile, 0, "", true, nullptr, 0);
  passed &= runCliTest("CLI No Leaks Are No Leak", {"-k", "--min-severity", "Medium"},
                       "==1== All heap blocks were freed -- no leaks are possible\n==1== \n", "", 0, "leaks");
  for (const std::string mode : {"auto", "asan"}) {
    std::string output;
    passed &= runCliTest("CLI LeakSanitizer after ASan (" + mode + ")",
                         {"-k", "--sanitizer", mode, "--unique", "--min-severity", "Medium",
                          "--csv-output", "/dev/stdout"},
                         asanDoubleFreeA + lsanLog, "Direct leak of 40 byte(s)", 0,
                         "detected memory leaks", true, &output);
    for (const std::string row : {",7,0,double-free,", ",9,,Direct leak,src/two.cpp,3,one(),",
                                  ",9,,Direct leak,src/two.cpp,4,two(),",
                                  ",9,,Indirect leak,src/two.cpp,4,two(),"}) {
      if (output.find(row) == std::string::npos) {
        std::cerr << "FAIL: CLI LeakSanitizer (" << mode << ") missing CSV row " << row << '\n';
        passed = false;
      }
    }
  }

  for (const std::string function : {"malloc", "strcpy", "operator new(unsigned long)"}) {
    const std::string runtimeFrame = "    #0 0x123 in " + function + " (/x/app+0x123)\n";
    const std::string staticRuntimeLeaks =
        "==9==ERROR: LeakSanitizer: detected memory leaks\n\n"
        "Direct leak of 40 byte(s) in 1 object(s) allocated from:\n" + runtimeFrame +
        "    #1 0x456 in one() src/c.cpp:6\n\n"
        "Direct leak of 24 byte(s) in 1 object(s) allocated from:\n" + runtimeFrame +
        "    #1 0x789 in two() src/c.cpp:7\n";
    std::string output;
    passed &= runCliTest("CLI Unique Static Sanitizer Calls (" + function + ")",
                         {"-k", "--unique", "--csv-output", "/dev/stdout"}, staticRuntimeLeaks,
                         ",9,,Direct leak,src/c.cpp,6,one(),", 0, "", true, &output);
    if (!output.contains(",9,,Direct leak,src/c.cpp,7,two(),")) {
      std::cerr << "FAIL: CLI Unique Static Sanitizer Calls (" << function
                << ") missing CSV row for two()\n";
      passed = false;
    }
  }

  passed &= runCliTest("CLI Own Function Named Like A Library Function", {"-k", "--csv-output", "/dev/stdout"},
                       "==9==ERROR: AddressSanitizer: SEGV on unknown address 0x0\n"
                       "    #0 0x123 in read src/io.c:3\n    #1 0x456 in main src/m.c:4\n",
                       ",9,,SEGV,src/io.c,3,read,");
  passed &= runCliTest("CLI Library Function Without Source", {"-k", "--github-actions"},
                       "==1== Syscall param write(buf) points to uninitialised byte(s)\n"
                       "==1==    at 0x1: write (in /usr/lib/libc.so.6)\n==1==    by 0x2: main (m.c:5)\n",
                       "::error file=m.c,line=5,");
  passed &= runCliTest("CLI YAML Output", {"-k", "--yaml-output", "/dev/stdout"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "- type: \"Invalid read of size 4\"");
  passed &= runCliTest("CLI YAML Error Without Stack", {"-k", "--yaml-output", "/dev/stdout"},
                       "==1== Invalid free()\n", "- type: \"Invalid free()\"", 0, "stack:");
  passed &= runCliTest("CLI YAML Frame Without Function", {"-k", "--yaml-output", "/dev/stdout"},
                       "==7==ERROR: AddressSanitizer: SEGV\n    #0 0x1  (/app+0x10)\n",
                       "- function: \"\"\n      location: \"in /app\"\n");
  passed &= runCliTest("CLI YAML Frame Without Location", {"-k", "--yaml-output", "/dev/stdout"},
                       "==7== Invalid read of size 4\n==7==    at 0x1: ???\n==7==    by 0x2: main (m.c:3)\n"
                       "==7==  Address 0x10c040 is 0 bytes after a block of size 4 alloc'd\n==7==    at 0x3: make (m.c:2)\n",
                       "- function: \"???\"\n    - function: \"main\"\n      location: \"m.c:3\"\n"
                       "    - function: \"make\"\n      location: \"m.c:2\"\n");
  passed &= testUnicodeReports();

  passed &= runCliTest("CLI Min Severity", {"-k", "--min-severity", "High"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n==12345== \n"
                       "==12345== 4 bytes in 1 blocks are definitely lost\n==12345==    at 0x2: g (g.c:2)\n",
                       "Invalid read", 0, "definitely lost");
  for (const std::string path : {"/tmp/lost+found/a", "/src/LeakTest/a"}) {
    passed &= runCliTest("CLI Severity Of An Open File", {"-k", "--min-severity", "High"},
                         "==1== Open file descriptor 3: " + path + "\n==1==    at 0x1: open (open64.c:41)\n", path);
  }

  // Same place twice: without the time filter the first one would win and hide the second.
  passed &= runCliTest("CLI After", {"--after", "00:00:02", "--before", "00:00:03", "--unique"},
                       "==00:00:00:01.000 12345== Invalid read of size 4\n==00:00:00:01.000 12345==    at 0x1: f (f.c:1)\n"
                       "==00:00:00:02.500 12345== Invalid read of size 4\n==00:00:00:02.500 12345==    at 0x1: f (f.c:1)\n",
                       "==00:00:00:02.500 12345== Invalid read of size 4\n", 0, "01.000");

  passed &= runCliTest("CLI Missing File", {"nonexistent.log"}, "", "", 1);
  passed &= runCliTest("CLI Missing Compressed File", {"nonexistent.log.gz"}, "", "", 1);

  passed &= runCliTest("CLI Strict Valid", {"-k", "--strict"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "Invalid read of size 4");
  passed &= runCliTest("CLI Strict Invalid", {"-k", "--strict"},
                       "==0== Invalid read of size 4\n==0==    at 0x1: f (f.c:1)\n",
                       "Strict mode requires an error type and a nonzero PID (entry starts at line 1)\n", 1);
  passed &= runCliTest("CLI Strict Sanitizer Report Without PID", {"-k", "--strict"}, "ERROR: AddressSanitizer: double-free\n",
                       "Strict mode requires", 1);
  passed &= runCliTest("CLI Rotate Without Output", {"-k", "--rotate-size-mb", "1"}, "",
                       "requires output file", 1);

  // Refused options get no input: the program may be gone before the test could write it.
  passed &= runCliTest("CLI Trailing Text In Number", {"-k", "-d", "5x"}, "",
                       "Error: -d: '5x' is not a whole number from 0 to 2147483647", 1);
  for (const std::string option : {"--depth", "--dep"}) {
    passed &= runCliTest("CLI Bad Depth " + option, {option, "x"}, "",
                         "Error: --depth: 'x' is not a whole number from 0 to 2147483647", 1);
  }
  passed &= runCliTest("CLI Bad Sanitizer", {"--sanitizer", "memcheck"}, "",
                       R"(Error: --sanitizer: 'memcheck' is not one of "auto" "valgrind" "asan")", 1);
  passed &= runCliTest("CLI Bad Color", {"--color=yes"}, "",
                       R"(Error: --color: 'yes' is not one of "auto" "always" "never")", 1);
  passed &= runCliTest("CLI Bad Stats Format", {"--stats-format", "xml"}, "",
                       R"(Error: --stats-format: 'xml' is not one of "text" "json")", 1);
  passed &= runCliTest("CLI Bad Severity", {"--min-severity", "high"}, "",
                       R"(Error: --min-severity: 'high' is not one of "Low" "Medium" "High")", 1, "\"\"");
  passed &= runCliTest("CLI Long Marker", {"--marker", std::string(1025, 'x')}, "",
                       "Error: --marker: Marker string too long (max 1024 bytes)", 1);
  passed &= runCliTest("CLI Folder as Pattern File", {"--include-type-file", "."}, "",
                       "Error: --include-type-file: ", 1);
  passed &= runCliTest("CLI Too Many Backups", {"--rotate-backups", "1001"}, "",
                       "Error: rotateBackups (--rotate-backups) must be from 0 to 1000", 1);
  passed &= runCliTest("CLI Empty Include Pid", {"-k", "--include-pid", ""}, "",
                       "Error: --include-pid: Value cannot be empty", 1);
  for (const std::string option : {"-e", "-o", "--output", "--include-function", "--config",
                                   "--suppressions", "--diff", "--csv-output", "--dump-config",
                                   "--exclude-thread", "--exclude-source"}) {
    passed &= runCliTest("CLI Empty Value " + option, {"--unique", option, ""}, "",
                         "Error: " + option + ": Value cannot be empty", 1);
  }
  for (const std::string option : {"--include-type", "--color"}) {
    passed &= runCliTest("CLI Empty Value After Equals " + option, {option + "="}, "",
                         "Error: " + option + ": Value cannot be empty", 1);
  }
  passed &= runCliTest("CLI Bare Color", {"-k", "--color"}, "==1== Invalid free()\n", "\033[31m==1== Invalid free()\033[0m");
  for (const std::string option : {"--no-such-option", "-Z", "--depth", "-d", "--unique=yes", "--help=yes"}) {
    const auto name = "CLI Invalid Option " + option;
    passed &= runCliTest(name, {option}, "", "Error: Invalid option. Use -h for help.", 1, "Usage:");
    std::string out;
    passed &= runCliTest(name + " stdout", {option}, "", "", 1, "Usage:", false, &out) &&
              expect_text(name + " stdout", out, "");
  }
  passed &= runCliTest("CLI Whitespace Pattern", {"--include-function", " \t"}, "", "");
  std::string pidConflict;
  passed &= runCliTest("CLI Conflicting PIDs",
                       {"--include-pid", "7", "--include-pid", "8", "--exclude-pid", "9", "--exclude-pid", "8", "--exclude-pid", "7",
                        "--include-thread", "2", "--exclude-thread", "2"},
                       "", "", 1, "", true, &pidConflict);
  passed &= expect_text("CLI First Conflict", pidConflict, "Error: Conflict: PID 8 is both included and excluded.\n");
  passed &= runCliTest("CLI Conflicting Thread Options",
                       {"--include-thread", "2", "--include-thread", "3", "--exclude-thread", "3"},
                       "", "Conflict: Thread 3 is both included and excluded.", 1);
  passed &= runCliTest("CLI Before Drops Errors Without A Time", {"-k", "--before", "00:00:02"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n", "", 0, "Invalid");
  passed &= runCliTest("CLI Reversed Times", {"--after", "00:00:02.001", "--before", "00:02"},
                       "", "--after (timeAfter) is later than --before (timeBefore)", 1);
  passed &= runCliTest("CLI Excluded One of Two Types",
                       {"-k", "--include-type", "Invalid", "--include-type", "Mismatched", "-e", "Mismatched"},
                       "==1== Invalid free() / delete / delete[] / realloc()\n==1==    at 0x1: shown (f.c:1)\n"
                       "==1== Mismatched free() / delete / delete []\n==1==    at 0x1: hidden (f.c:2)\n",
                       "shown", 0, "hidden");

  const std::string patternFile = "cli_invocations_patterns.txt";
  std::ofstream(patternFile) << "DropMe\r\n\r\n\n";
  const std::string emptyPatterns = "cli_invocations_empty_patterns.txt";
  const std::string blankPatterns = "cli_invocations_blank_patterns.txt";
  std::ofstream(emptyPatterns) << "#1 \n read";
  passed &= runCliTest("CLI Pattern File With Blanks And A Hash", {"-k", "--exclude-type-file", emptyPatterns},
                       "==1== Thread #1 unlocked a not-locked lock at 0x1\n==1==    at 0x1: hidden (f.c:1)\n==1== \n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: hidden (f.c:2)\n==1== \n"
                       "==1== Thread #12 unlocked a not-locked lock at 0x1\n==1==    at 0x1: shown (f.c:3)\n",
                       "shown", 0, "hidden");
  std::ofstream(emptyPatterns) << "";
  std::ofstream(blankPatterns) << "\r\n \t\r\n\n";
  for (const std::string option : {"--include-type-file", "--include-function-file"}) {
    passed &= runCliTest("CLI Empty " + option, {option, emptyPatterns}, "",
                         "Error: " + option + ": No patterns in " + emptyPatterns, 1);
    passed &= runCliTest("CLI Blank " + option, {option, patternFile, option, blankPatterns},
                         "", blankPatterns, 1);
  }
  passed &= runCliTest("CLI Empty Exclude Files",
                       {"--exclude-type-file", emptyPatterns, "--exclude-function-file", emptyPatterns},
                       "", "");
  std::filesystem::remove(emptyPatterns);
  std::filesystem::remove(blankPatterns);
  passed &= runCliTest("CLI Pattern File Blank Line", {"-k", "--exclude-type-file", patternFile},
                       "==12345== Invalid read KeepMe\n==12345==    at 0x1: f (f.c:1)\n"
                       "==12345== Invalid read DropMe\n==12345==    at 0x1: f (f.c:1)\n",
                       "KeepMe", 0, "DropMe");
  const std::string patternConfig = "cli_invocations_patterns_config.json";
  std::ofstream(patternConfig) << R"({"exclude":{"types":["ConfigOnly"]}})";
  passed &= runCliTest("CLI Combines Config and Pattern File Filters",
                       {"-k", "--exclude-type-file", patternFile, "--config", std::filesystem::absolute(patternConfig)},
                       "==12345== Invalid read KeepMe\n==12345==    at 0x1: f (f.c:1)\n"
                       "==12345== Invalid read DropMe\n==12345==    at 0x1: f (f.c:1)\n"
                       "==12345== Invalid read DropConfigOnly\n==12345==    at 0x1: f (f.c:1)\n",
                       "KeepMe", 0, "Drop");
  passed &= runCliTest("CLI Combines Config and Filter Options",
                       {"-k", "--config", patternConfig, "--include-type", "Invalid",
                        "--include-function", "keep", "--exclude-function", "keepNot"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: keep (shown.c:1)\n"
                       "==1== Mismatched free() / delete / delete []\n==1==    at 0x1: keep (hidden.c:1)\n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: other (hidden.c:2)\n"
                       "==1== Invalid read of size 4\n==1==    at 0x1: keepNot (hidden.c:3)\n",
                       "keep (shown.c:1)", 0, "hidden");
  std::filesystem::remove(patternConfig);
  std::filesystem::remove(patternFile);

  const std::string oneLog = "cli_invocations_one.log";
  const std::string twoLog = "cli_invocations_two.log";
  const std::string oneLogContents = "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n";
  const std::string twoLogContents = "==12345== Invalid write of size 4\n==12345==    at 0x2: g (g.c:2)\n";
  std::ofstream(oneLog) << oneLogContents;
  std::ofstream(twoLog) << twoLogContents;

  const std::string missingReason = std::string(": ") + std::strerror(ENOENT) + '\n';
  for (const auto& [option, name] : std::vector<std::pair<std::string, std::string>>{
           {"-o", "./cli_invocations_missing/out.log"},
           {"--html-report", "cli_invocations_missing/report.html"},
           {"--html-report", "cli_invocations_missing/r.html.gz"},
           {"--markdown-report", "cli_invocations_missing/r.md"},
           {"--stats-json", "cli_invocations_missing/stats.json"}}) {
    passed &= runCliTest("CLI Missing Folder " + name, {"-k", option, name, oneLog}, "",
                         "Error: Failed to open file: " + name + missingReason, 1, "Invalid read");
  }
  for (const auto& [option, name, message] : std::vector<std::array<std::string, 3>>{
           {"--stats-json", "/stats.json", "Absolute paths are not allowed for security reasons: /stats.json\n"},
           {"--stats-json", "-", "Cannot open '-' as a file\n"},
           {"-o", "-", "Cannot open '-' as a file\n"},
           {"--dump-config", "-", "Cannot open '-' as a file\n"},
           {"-o", "../a.log", "Path traversal attempt detected: ../a.log\n"},
           {"-o", "a;b.log", "Path contains dangerous characters: a;b.log\n"}}) {
    passed &= runCliTest("CLI Wrong Output Name " + option + ' ' + name, {"-k", option, name, oneLog}, "",
                         message, 1, "Invalid read");
  }
  for (const char* option : {"--csv-output", "--yaml-output", "--html-report", "--markdown-report"}) {
    passed &= runCliTest(std::string("CLI Full Disk ") + option, {"-k", option, "/dev/full", oneLog},
                         "", "Error: Failed to write /dev/full\n", 1);
    passed &= runCliTest(std::string("CLI Output Named Dash ") + option, {"-k", option, "-", oneLog},
                         "", "Cannot open '-' as a file\n", 1, "Invalid read");
    passed &= testCompressorFailures(option);
  }
  std::string help, version;
  passed &= runCliTest("CLI Help Names the Program", {"--help"}, "", "", 0, "", true, &help);
  passed &= runCliTest("CLI Version", {"--version", "-d", "x"}, "", "", 0, "", true, &version); // nothing behind it is read
  if (!help.starts_with("Usage: vglog-filter [") || version != "vglog-filter version " VGLOG_FILTER_VERSION "\n") {
    std::cerr << "FAIL: CLI Help or Version heading\n" << help << version;
    passed = false;
  }
  passed &= runCliTest("CLI Folder as Input", {"-k", "."}, "", "Is a directory", 1);
  // "." is a folder; with an empty input --json-array writes only its two brackets.
  const std::string closedCsv = "cli_invocations_closed.csv";
  for (const std::string& command : {std::string(" --version > /dev/full"), std::string(" --help > /dev/full"),
                                     " --diff " + oneLog + ' ' + twoLog + " > /dev/full",
                                     std::string(" -k < ."), std::string(" -k --json-array < /dev/null > /dev/full"),
                                     " -k --csv-output " + closedCsv + ' ' + oneLog + " >&-",
                                     " -p " + oneLog + " > /dev/null 2> /dev/full",
                                     std::string(" --dump-config /dev/stdout >&-")}) {
    const int status = std::system(("\"" + programPath + "\" 2> /dev/null" + command).c_str());
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 1) {
      std::cerr << "FAIL: CLI Exit Code of" << command << "\n";
      passed = false;
    }
  }
  if (read_file_to_string(closedCsv).contains("==12345==")) {
    std::cerr << "FAIL: CLI Text In A Report Beside A Closed Output\n";
    passed = false;
  }
  const int closedError = std::system(("\"" + programPath + "\" --csv-output " + closedCsv + " no.log 2>&-").c_str());
  if (!WIFEXITED(closedError) || WEXITSTATUS(closedError) != 1 || read_file_to_string(closedCsv).contains("no.log")) {
    std::cerr << "FAIL: CLI Message In A Report Beside A Closed Error Output\n";
    passed = false;
  }
  std::filesystem::remove(closedCsv);
  const std::string jsonConfig = "cli_invocations_json_config.json";
  std::ofstream(jsonConfig) << R"({"json":false,"statsFormat":"text"})";
  passed &= runCliTest("CLI JSON Before Config", {"-k", "--json", "--config", jsonConfig, oneLog},
                       "", R"({"type":"record")");
  passed &= runCliTest("CLI Stats Format Before Config",
                       {"-k", "-p", "--stats-format", "json", "--config", jsonConfig, oneLog}, "", R"({"linesRead":2,)");
  std::ofstream(jsonConfig) << R"({"json":false,"jsonArray":true,"detailedJson":true})";
  passed &= runCliTest("CLI JSON After Config", {"-k", oneLog, "--config", jsonConfig, "--json"},
                       "", R"("location":"f.c:1"}]}])");
  std::ofstream(jsonConfig) << R"({"exclude":{"threads":[3]}})";
  passed &= runCliTest("CLI Conflicting Threads", {"--config", jsonConfig, "--include-thread", "3"},
                       "", "Thread 3", 1);
  passed &= runCliTest("CLI Disjoint IDs",
                       {"--config", jsonConfig, "--include-thread", "4", "--include-pid", "7",
                        "--include-pid", "7", "--exclude-pid", "8"}, "", "");
  std::filesystem::remove(jsonConfig);
  passed &= runCliTest("CLI Missing Config", {"-k", "--config", jsonConfig, oneLog}, "",
                       "Could not read config file " + jsonConfig + ": No such file or directory", 1, "Invalid read");
  passed &= runCliTest("CLI Folder as Config", {"-k", "--config", ".", oneLog}, "",
                       "Could not read config file .: Is a directory", 1, "Invalid read");
  const std::string invalidJson = "Error: Config file " + jsonConfig + " is not a valid JSON object (line 1, column ";
  std::ofstream(jsonConfig) << R"({"exclude":)";
  passed &= runCliTest("CLI Broken Config", {"-k", "--config", jsonConfig, oneLog}, "",
                       invalidJson + "12)\n", 1, "Invalid read");
  for (const bool truncated : {false, true}) {
    const std::string arrays = truncated ? std::string(100000, '[')
                                         : std::string(64, '[') + '0' + std::string(64, ']') + '}';
    std::ofstream(jsonConfig) << R"({"filter":)" << arrays;
    const std::string name = truncated ? "CLI Truncated Overdeep Config" : "CLI Overdeep Config";
    std::string output;
    passed &= runCliTest(name, {"-k", "--config", jsonConfig, oneLog}, "", invalidJson, 1, "", true, &output);
    passed &= expect_text(name, output, invalidJson + "74)\n");
  }
  std::ofstream(jsonConfig) << R"({"filter":{"minSeverity":"Low"}})";
  passed &= runCliTest("CLI Valid Config", {"-k", "--config", "missing.json", "--config", jsonConfig, oneLog}, "",
                       "Invalid read of size 4"); // only the last file counts
  std::filesystem::remove(jsonConfig);

  const std::string absGz = std::filesystem::absolute("cli_invocations_one.log.gz").string();
  passed &= runCliTest("CLI Refused Second Gz Path", {"-k", oneLog, absGz}, "",
                       "Absolute paths are not allowed", 1);
  passed &= runCliTest("CLI Refused Diff Baseline Gz", {"-k", "--diff", absGz, oneLog}, "",
                       "Absolute paths are not allowed", 1);
  for (const auto& [tool, suffix] : {std::pair<std::string, std::string>{"gzip", ".gz"}, {"zstd", ".zst"}}) {
    const std::string packed = oneLog + suffix;
    const std::string marked = "{ cat " + twoLog + "; echo Successfully downloaded debug; cat " + oneLog +
                               "; yes | head -c 300000; } | ";
    if (std::system((marked + tool + " > " + packed + " 2> /dev/null").c_str()) != 0) {
      std::cout << "SKIP: CLI Compressed Input, no " << tool << "\n";
    } else {
      passed &= runCliTest("CLI Compressed Input " + suffix, {packed}, "",
                           "==12345== Invalid read of size 4\n==12345==    f (f.c:1)\n", 0, "Invalid write");
      // Nobody reads the rest, so the program that unpacks the file fails.
      passed &= runCliTest("CLI Max Errors Compressed Input " + suffix, {"-k", "--max-errors", "1", packed}, "",
                           "Invalid write", 0, "Error processing");
    }
    std::filesystem::remove(packed);
  }
  const std::string binaryLog = "cli_invocations_binary.log";
  for (const auto& [command, magic] : std::vector<std::pair<std::string, std::string>>{
           {"gzip -dc FILE | vglog-filter", "\x1f\x8b"}, {"zstd -dc FILE | vglog-filter", "\x28\xb5\x2f\xfd"},
           {"xz -dc FILE | vglog-filter", {"\xfd" "7zXZ\0", 6}}, {"bzip2 -dc FILE | vglog-filter", "BZh"},
           {"unzip FILE", "PK\x03\x04"}, {"iconv -f UTF-16 -t UTF-8 FILE | vglog-filter", "\xff\xfe"}}) {
    const std::string message = "This input is not plain text. Convert it first, for example with " + command + "\n";
    passed &= runCliTest("CLI Binary Stdin " + command, {"-m", "CUT", oneLog, "-"},
                         magic + "CUT\n", "Error processing file -: " + message, 1);
    std::ofstream(binaryLog) << magic << "\nCUT\n" << oneLogContents;
    passed &= runCliTest("CLI Binary Baseline " + command, {"-m", "CUT", "--diff", binaryLog, twoLog},
                         "", "Error loading baseline: " + message, 1, "Diff Report");
  }
  std::ofstream(binaryLog) << "\xfd" "7zXZx\nCUT\nBZh\n" << oneLogContents;
  passed &= runCliTest("CLI Compression Only On The First Line", {"-m", "CUT", "--diff", binaryLog, "-"},
                       "\x1f\x8b", "Error loading target: This input is not plain text.", 1, "Diff Report");
  std::ofstream{binaryLog}; // now empty
  passed &= runCliTest("CLI Empty Input", {"-k", oneLog, binaryLog, "-"}, "",
                       "\nWarning: Nothing to read in '" + binaryLog + "'\nWarning: Nothing to read in '-'\n", 0, "in '" + oneLog);
  std::filesystem::remove(binaryLog);
  passed &= runCliTest("CLI Stdin Then File", {"-k", "-", oneLog}, "", "Invalid read of size 4");
  const std::string notStarted = "valgrind: ./app: No such file or directory";
  passed &= runCliTest("CLI Valgrind Did Not Start", {"-k", "--json", "-", oneLog},
                       notStarted + "\r::error::x\nsee valgrind: x\n", notStarted + "\n{\"type\":\"record\"");
  passed &= runCliTest("CLI Valgrind Did Not Start Report", {"-k", "--json", "-", oneLog}, notStarted + "\n",
                       "{\"type\":\"record\"", 0, notStarted, false);
  // Some containers allow more open files than Valgrind can handle.
  const std::string noFiles = "Valgrind: FATAL: Private file creation failed.\n   The current file descriptor limit is 1073741804.\n";
  const std::string wrapper = "app: no profile for Valgrind: FATAL: libcfile\n";
  passed &= runCliTest("CLI Valgrind Without Files", {"-k", "--json"}, wrapper + "--30:0:libcfile " + noFiles, noFiles, 0, "libcfile");
  passed &= runCliTest("CLI Valgrind Without Files Report", {"-k", "--json"}, "--30:0:libcfile " + noFiles, "", 0, "file", false);
  // Valgrind that fails later shows its own stack, which is no error of the program.
  const std::string crash = "Helgrind: hg_main.c:5411 (hg_handle_client_request): Assertion 'found' failed.\n";
  const std::string wrongRule = "==9== FATAL: in suppressions file \"bad.supp\" near line 4:\n==9==    missing stack trace\n";
  const std::string unknownCall = "--194-- WARNING: unhandled amd64-linux syscall: 1000\n";
  passed &= runCliTest("CLI Valgrind Failed", {"-k", "--json"},
                       crash + "==1==    at 0x58: show_sched_status_wrk.lto_priv.0 (in /usr/lib/valgrind/helgrind-amd64-linux)\n"
                       "==1==    by 0x59: report_and_quit (in /usr/lib/valgrind/helgrind-amd64-linux)\n==1== \n" +
                       unknownCall + "--194-- You may be able to write your own handler.\n" + wrongRule,
                       crash + unknownCall + wrongRule, 0, "record");
  passed &= runCliTest("CLI Valgrind Failed With A Filter", {"-k", "--include-type", "Invalid read"}, wrongRule, wrongRule);
  // Only the text shows that Valgrind left errors out. The other outputs would look complete.
  for (const std::string message : {"==9== More than 1000 different errors detected.  I'm not reporting any more.\n"
                                    "==9== Final error counts will be inaccurate.  Go fix your program!\n",
                                    "==9==     Valgrind's memory management: out of memory:\n"
                                    "==9==        newSuperblock's request for 1048576 bytes failed.\n"}) {
    const std::string name = "CLI Valgrind Left Errors Out " + message.substr(6, 14);
    std::string text;
    passed &= runCliTest(name, {"-k"}, message, message, 0, "", true, &text) && expect_text(name, text, message + '\n');
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"-k", "--json"}, {"-k", "--include-type", "Invalid read"}, {"-k", "--diff", oneLog, "-"}}) {
      passed &= runCliTest(name + args[1], args, message, message);
    }
    // They do not matter for a process that the user has left out.
    for (const auto& [option, pid] : {std::pair{"--exclude-pid", "9"}, {"--include-pid", "8"}}) {
      passed &= runCliTest(name + option, {"-k", "--json", option, pid}, message, "", 0, "==9==");
    }
    passed &= runCliTest(name + "Report", {"-k", "--json"}, message, "", 0, "==9==", false);
  }
  passed &= runCliTest("CLI GitHub Command When Valgrind Failed", {"--github-actions"}, "==9== FATAL: a\r::error::x\n",
                       "==9== FATAL: a::error::x\n", 0, "\r");
  const std::string damagedHeap = "valgrind: m_mallocfree.c:303 (get_bszB_as_is): Assertion 'bszB_lo == bszB_hi' failed.\n";
  passed &= runCliTest("CLI Valgrind Failed In Its Own Heap", {"-k"}, damagedHeap, damagedHeap, 0, damagedHeap + damagedHeap);
  const std::string panic = "Memcheck: the 'impossible' happened:\n";
  passed &= runCliTest("CLI Valgrind Failed In A Tool", {"-k", "--json"}, "\n7: " + panic + "   create_MC_Chunk: shadow area is accessible\n",
                       panic, 0, "record");
  const std::string failedCheck = "Memcheck: mc_main.c:5623 (mc_handle_request): the 'impossible' happened.\n";
  passed &= runCliTest("CLI Valgrind Failed In A Check", {"-k", "--json"}, "\n" + failedCheck + "\nhost stacktrace:\n", failedCheck, 0, "record");
  const std::string timedCall = "--00:00:00:01.500 9" + unknownCall.substr(5);
  passed &= runCliTest("CLI Valgrind Failed Below Lines Of Other Tools", {"-k"},
                       "-- WARNING: unhandled option X\n---- WARNING: unhandled option X\n7-- WARNING: unhandled option X\nTest 'option X' failed.\n" +
                       timedCall + crash, timedCall + crash, 0, "option X");
  passed &= runCliTest("CLI Valgrind Failed In A CRLF Log", {"-k"}, crash.substr(0, crash.size() - 1) + "\r\n", crash);
  passed &= runCliTest("CLI Valgrind Failed Below Other Lines", {"-k", "--json"},
                       "==1== Preferring higher priority redirection:\n==1==    at 0x58: show_sched_status_wrk (m_libcassert.c:426)\n"
                       "==1==    by 0x59: report_and_quit (m_libcassert.c:497)\n", "", 0, "record");
  passed &= runCliTest("CLI Valgrind Failed Without Names", {"-k", "--json"},
                       "==1==    at 0x58: ??? (in /usr/lib64/valgrind/memcheck-amd64-linux)\n"
                       "==1==    by 0x59: ??? (in /usr/lib64/valgrind/memcheck-amd64-linux)\n==1==    by 0x5A: ???\n", "", 0, "record");
  passed &= runCliTest("CLI Program In A Folder Of Valgrind", {"-k", "--json"},
                       "==1== Possible data race during write of size 4 at 0x1 by thread #2\n==1==    at 0x1: ??? (in /usr/lib64/valgrind/app)\n", "record");
  passed &= runCliTest("CLI Program Named Like A Tool Of Valgrind", {"-k", "--json"},
                       "==1== Possible data race during write of size 4 at 0x1 by thread #2\n==1==    at 0x1: ??? (in /x/app-amd64-linux)\n", "record");
  passed &= runCliTest("CLI Function Named Like One Of Valgrind", {"-k", "--json"},
                       "==1== Possible data race during write of size 4 at 0x1 by thread #2\n==1==    at 0x1: report_and_quit (a.c:4)\n", "record");
  for (const char* option : {"-k", "-v"}) {
    passed &= runCliTest("CLI Message With A Stack", {"-k", option, "--json"},
                         "**1** flushed\n==1==    at 0x1: VALGRIND_PRINTF_BACKTRACE (valgrind.h:7352)\n==1==    by 0x2: main (a.c:4)\n",
                         "", 0, "record");
  }
  passed &= runCliTest("CLI Message About New", {"-k", "--json"},
                       "**1** new/new[] calls: 3\n==1==    at 0x1: VALGRIND_PRINTF_BACKTRACE (valgrind.h:7352)\n==1==    by 0x2: main (a.c:4)\n",
                       "", 0, "record");
  // Valgrind's own copies of functions tell in the same way why they end the program, and that is an error.
  for (const auto& [front, message, expected] : std::vector<std::array<std::string, 3>>{
           {"**1** ", "*** strcpy_chk: buffer overflow detected ***: program terminated",
            "::error file=a.c,line=4,title=*** strcpy_chk%3A buffer overflow detected ***%3A program terminated::"},
           {"12: **00:00:01.500 1** ", "new/new[] failed and should throw an exception, but Valgrind\n"
            "12: **00:00:01.500 1**    cannot throw exceptions and so is aborting instead.  Sorry.",
            "::==00:00:01.500 1== new/new[] failed and should throw an exception, but Valgrind\n"
            "==00:00:01.500 1== new/new[] failed and should throw an exception, but Valgrind\n"
            "==00:00:01.500 1==    cannot throw exceptions and so is aborting instead.  Sorry.\n==1==    VALGRIND_PRINTF"},
           {"**1** ", "Program aborting because of call to valloc",
            "::error file=a.c,line=4,title=Program aborting because of call to valloc::"}}) {
    passed &= runCliTest("CLI Program Ended By Valgrind " + message, {"-k", "--github-actions"},
                         "**3** failed\n==1== Warning: set address range perms: large range [0x1, 0x2)\n" + front + message + "\n==1==    at 0x1: VALGRIND_PRINTF_BACKTRACE (valgrind.h:6815)\n"
                         "==1==    by 0x2: copy (a.c:4)\n", expected, 0, " failed\n");
  }
  // With -q it can be the first line of Valgrind in the log of a CI service.
  passed &= runCliTest("CLI Program Ended By Valgrind With CRLF", {"-k", "--json"},
                       "09:00 **1** *** strcpy_chk: buffer overflow detected ***: program terminated\r\n"
                       "09:00 ==1==    at 0x1: copy (a.c:4)\r\n",
                       R"("signature":"*** strcpy_chk: buffer overflow detected ***: program terminated\n)");
  // The same holds for a sanitizer that cannot go on. Inside a report its messages belong to the report.
  const std::string fatal = "==8==LeakSanitizer has encountered a fatal error.";
  for (const char* sanitizer : {"auto", "asan"}) {
    passed &= runCliTest(std::string("CLI Sanitizer Failure ") + sanitizer, {"-k", "--json", "--sanitizer", sanitizer},
                         "=== Sandbox ===\n" + fatal + "\r::error::x\n", fatal + '\n', 0, "===") &&
              runCliTest(std::string("CLI Sanitizer Failure Text ") + sanitizer, {"-k", "--sanitizer", sanitizer, "-"},
                         fatal + '\n', "", 0, "fatal", false);
  }
  // A CI service adds the time to every line, also to those in front of the first report.
  const std::string suspended = "==8==Running thread 9 was not suspended. False leaks are possible.\n";
  for (const std::string time : {"2026-12-28T00:00:09.0000000Z ", "[job 1]  ", "> "}) {
    passed &= runCliTest("CLI Failures Behind " + time, {"-k", "--json"},
                         time + "Found valgrind: /usr/bin/valgrind\n" + time + notStarted + "\n" + time + "run-valgrind: 3 tests passed\n" +
                         time + "test_valgrind: ok\n" + time + damagedHeap + time + unknownCall +
                         time + timedCall + time + fatal + "\n", notStarted + "\n" + damagedHeap + unknownCall + timedCall + fatal + "\n", 0, "Found");
    passed &= runCliTest("CLI Doubtful Leaks Behind " + time, {"-k"}, time + suspended, suspended, 0, time);
  }
  passed &= runCliTest("CLI Program Ended By Valgrind Behind A Time", {"-k", "--json"},
                       "7: ==1== Command: ./a\r\n7: **1** Program aborting because of call to pvalloc\r\n7: ==1==    at 0x1: copy (a.c:4)\r\n",
                       "\"raw\":\"==1== Program aborting because of call to pvalloc");
  passed &= runCliTest("CLI Sanitizer Leaves Leaks Out", {"-k", "--json"},
                       "Omitting 2 files.\n==7==ERROR: LeakSanitizer: detected memory leaks\n\nThe 1 top leak(s):\n"
                       "Direct leak of 4 byte(s) in 1 object(s) allocated from:\n    #0 0x1 in f a.c:1\n\n"
                       "Omitting 3 more leak(s).\nSUMMARY: LeakSanitizer: 9 byte(s) leaked in 4 allocation(s).\n",
                       "Omitting 3 more leak(s).\n", 0, "files");
  passed &= runCliTest("CLI Sanitizer Flags And Named Program", {"-k", "--json"},
                       "AddressSanitizer: ERROR: Flag parsing failed.\n==app==7==ERROR: AddressSanitizer failed to allocate 0x9 bytes\n",
                       "AddressSanitizer: ERROR: Flag parsing failed.\n==app==7==ERROR: AddressSanitizer failed to allocate 0x9 bytes\n");
  // The text in front could be a command for GitHub's runner.
  const std::string check = "LeakSanitizer: CHECK failed: sanitizer_allocator_secondary.h:177\n";
  const std::string noFile = "AddressSanitizer: failed to read suppressions file 'missing.supp'\n";
  const std::string nested = "==7==AddressSanitizer: nested bug in the same thread, aborting.\n";
  passed &= runCliTest("CLI Sanitizer Without A Number", {"-k", "--json"},
                       check + "::error::" + noFile + "WARNING: \r::error::XSanitizer: x\n" + nested.substr(5),
                       check + noFile + nested.substr(5), 0, "::");
  passed &= runCliTest("CLI Sanitizer Failure In A Report", {"-k"}, access + nested, "app.c:5\n" + nested, 0, "", false);
  const std::string limit = "==7==AddressSanitizer: soft rss limit exhausted (300Mb vs 379Mb)\n";
  passed &= runCliTest("CLI Sanitizer Failure After A Report", {"-k"},
                       access + "SUMMARY: AddressSanitizer: heap-use-after-free app.c:5 in read_byte\n==7==ABORTING\n" + limit,
                       limit, 0, "ABORTING");
  const std::string sand = "==1== Invalid read of size 4\n==1==    at 0x1: Sand (s.c:1)\n";
  passed &= runCliTest("CLI Name Like A Sanitizer", {"-k"}, sand, "==1==    Sand (s.c:1)\n", 0, "", false) &&
            runCliTest("CLI Name Like A Sanitizer Left Out", {"-k", "--sanitizer", "asan"}, sand, "", 0, "Sand");
  for (const auto& [headline, tool] :
       {std::pair<std::string, std::string>{"WARNING: ThreadSanitizer: data race (pid=7)\n", "ThreadSanitizer"},
        {"FATAL: ThreadSanitizer: unexpected memory mapping\n", "ThreadSanitizer"},
        {"==7==ERROR: HWAddressSanitizer: tag-mismatch on address\n", "HWAddressSanitizer"},
        {"==7==WARNING: MemorySanitizer: use-of-uninitialized-value\n", "MemorySanitizer"},
        {"a.c:5:7: runtime error: shift exponent 40 is too large\n", "UndefinedBehaviorSanitizer"},
        {"12:00:00 {\"type\":\"record\",\"raw\":\"==1== Invalid read\\n\",\"signature\":\"\"}\n", "vglog-filter --json"},
        {"3: [{\"type\":\"record\",\"raw\":\"Direct leak of 8 byte(s)\\n\"}]\n", "vglog-filter --json"},
        {"12:00:00 {\"type\":\"record\",\"raw\":\"==1==ERROR: AddressSanitizer: SEGV\\n\"}\n", "vglog-filter --json"},
        {"12:00:00 <protocolversion>4</protocolversion>\n", "valgrind --xml=yes"}}) {
    const std::string unread = "Warning: Reports of " + tool + " are not read.\n";
    std::string errors;
    passed &= runCliTest("CLI Unread Report Of " + tool, {"-k", "--json"}, headline + headline + fatal + '\n', "", 0, "", true,
                         &errors) &&
              expect_text("CLI Unread Report Of " + tool, errors, unread + fatal + '\n') &&
              runCliTest("CLI Array Beside An Unread Report Of " + tool, {"-k", "--json-array"}, headline, "[]", 0, "Warning", false);
  }
  passed &= runCliTest("CLI Sanitizer Report For The Valgrind Parser", {"-k", "--json", "--sanitizer", "valgrind"}, access,
                       "Warning: Reports of AddressSanitizer are not read.\n", 0, "==7==");
  passed &= runCliTest("CLI Runtime Error Of A Program", {"-k"}, "panic: runtime error: x\n: runtime error: x\n", "", 0,
                       "Warning");
  // Without the message these inputs would look like logs without errors. Both hold a marker.
  const std::string xmlLog = "cli_invocations_xml.log";
  const std::string xml = "<?xml version=\"1.0\"?>\n\n<valgrindoutput>\n==1== Successfully downloaded debug info\n<tool>memcheck</tool>\n";
  std::ofstream(xmlLog) << xml;
  for (const std::string& input : {std::string("-"), xmlLog}) {
    passed &= runCliTest("CLI Valgrind XML " + input, {input, oneLog}, xml,
                         "Valgrind's XML output is not supported. Run Valgrind without --xml=yes.\n" + oneLogContents.substr(0, 20), 1);
  }
  std::ofstream(xmlLog) << "<valgrindoutput>\n</valgrindoutput>\n{\"type\":\"record\",\"raw\":\"\"}\nCUT\n" << twoLogContents;
  passed &= runCliTest("CLI Reports Above Marker", {"-m", "CUT", xmlLog}, "", "Invalid write of size 4");
  std::ofstream(xmlLog) << "12:00 <protocolversion>4</protocolversion>\r\n12:00 Successfully downloaded debug info\r\n"
                           "12:00 </valgrindoutput>\r\n";
  passed &= runCliTest("CLI Marker In A Report Behind Time Stamps", {xmlLog}, "", "Warning: Reports of valgrind --xml=yes are not read.\n");
  std::ofstream(xmlLog) << oneLogContents << "error: expected <valgrindoutput>\nCUT\n" << twoLogContents;
  passed &= runCliTest("CLI Marker Below A Sentence About XML", {"-m", "CUT", xmlLog}, "", twoLogContents.substr(0, 20), 0, "Invalid read") &&
            runCliTest("CLI Sentence About XML", {xmlLog}, "", "Invalid read", 0, "Warning");
  std::filesystem::remove(xmlLog);
  for (const std::string option : {"--json", "--json-array"}) {
    std::string report;
    passed &= runCliTest("CLI Report For A Baseline " + option, {"-k", option, oneLog}, "", "Invalid read", 0, "", false, &report);
    passed &= runCliTest("CLI JSON Report As Baseline " + option, {"-m", "Invalid read", "--diff", "-", twoLog}, report,
                         "Error loading baseline: This is a JSON report of vglog-filter. Use the log that it was made from.\n",
                         1, "New Errors");
  }
  passed &= runCliTest("CLI Long JSON Report", {"-k"}, R"([{"type":"record","raw":")" + std::string(1024 * 1024, 'x'),
                       "This is a JSON report", 1);
  passed &= runCliTest("CLI File Then Stdin", {"-k", oneLog, "-"},
                       "==12345== Invalid write of size 8\n==12345==    at 0x3: h (h.c:3)\n",
                       "Invalid write of size 8");
  passed &= runCliTest("CLI Diff Report Missing Folder",
                       {"-k", "--diff", oneLog, twoLog, "--html-report", "cli_invocations_missing/report.html"}, "",
                       "  [Invalid write of size 4] 12345 at g (g.c:2)\n\nFIXED ERRORS LIST:\n"
                       "  [Invalid read of size 4] 12345 at f (f.c:1)\n"
                       "Error: Failed to open file: cli_invocations_missing/report.html" + missingReason, 1);
  passed &= runCliTest("CLI Interrupted After An Error", {"-k", "cli_invocations_missing.log", "-"},
                       oneLogContents + "==12345== \n", "Invalid read of size 4", 1, "", false, nullptr, SIGTERM);
  for (const auto& [baseline, target] : {std::pair<std::string, std::string>{"-", oneLog}, {oneLog, "-"}}) {
    passed &= runCliTest("CLI Interrupted Diff", {"-k", "--diff", baseline, target}, twoLogContents,
                         "Loading baseline: ", 130, "Diff Report", true, nullptr, SIGTERM);
  }
  passed &= runCliTest("CLI Memory Of Two Inputs", {"-M", oneLog, twoLog}, "", "completed processing for all_inputs: ");
  passed &= runCliTest("CLI Diff Shows No Progress", {"-k", "-p", "--diff", oneLog, twoLog}, "",
                       "New Errors: 1\n", 0, "Processing");
  // A leak without the headline of its report belongs to an unknown process.
  const std::string unnumbered = "Direct leak of 8 byte(s) in 1 object(s) allocated from:\n    #0 0x1 in f a.c:3\n";
  for (const auto& [option, expected] : std::vector<std::pair<std::string, std::string>>{
           {"--csv-output", "\n,,,Direct leak,a.c,3,f,"}, {"--yaml-output", "- type: \"Direct leak\"\n  stack:"},
           {"--html-report", ">PID: -<br>TID: -</td>"}, {"--markdown-report", "| <code>Direct leak</code> | - | "}}) {
    passed &= runCliTest("CLI Unknown Process " + option, {"-k", option, "/dev/stdout"}, unnumbered, expected);
  }
  passed &= runCliTest("CLI Unknown Process In A Comparison", {"--diff", oneLog, "-"}, unnumbered, "\n  [Direct leak] at f (a.c:3)\n");
  passed &= runCliTest("CLI Unknown Process In A Comparison As JSON", {"--json", "--diff", oneLog, "-"}, unnumbered,
                       "\"type\": \"Direct leak\",\n      \"function\": \"f\"");
  passed &= runCliTest("CLI Diff With A Filter", {"-k", "--exclude-type", "Invalid write", "--diff", oneLog, twoLog}, "",
                       "New Errors: 0");
  passed &= runCliTest("CLI Diff Two Target Files", {"-k", "--diff", oneLog, oneLog, twoLog}, "",
                       "New Errors: 1");
  passed &= runCliTest("CLI Diff Stdin Baseline", {"-k", "--diff", "-", oneLog}, oneLogContents,
                       "New Errors: 0\nFixed Errors: 0\n");
  passed &= runCliTest("CLI Diff Default Stdin Target", {"-k", "--diff", oneLog}, oneLogContents,
                       "New Errors: 0\nFixed Errors: 0\n");
  passed &= runCliTest("CLI Diff Regression Above 100 Percent",
                       {"-k", "--json", "--diff", oneLog, twoLog, "-"}, maxErrWrite8,
                       "\"regressionRate\": 200,\n    \"fixRate\": 100\n");

  const std::string orderedLog = "cli_invocations_diff_ordered.log";
  const std::string diffLimitConfig = "cli_invocations_diff_limit.json";
  const std::string twoCommon = "\"totalNew\": 0,\n    \"totalFixed\": 0,\n    \"totalCommon\": 2,\n";
  std::ofstream(orderedLog) << oneLogContents << twoLogContents;
  std::ofstream(diffLimitConfig) << R"({"filter":{"maxErrors":1}})";
  passed &= runCliTest("CLI Diff Reordered Errors With Limit",
                       {"-k", "--max-errors", "1", "--json", "--diff", orderedLog},
                       twoLogContents + oneLogContents, twoCommon);
  passed &= runCliTest("CLI Diff Multiple Targets With Configured Limit",
                       {"-k", "--config", diffLimitConfig, "--json", "--diff", orderedLog,
                        twoLog, oneLog, twoLog}, "", twoCommon);
  passed &= runCliTest("CLI Filtering Honors Configured Limit", {"-k", "--config", diffLimitConfig, orderedLog},
                       "", "Invalid read", 0, "Invalid write");
  std::filesystem::remove(orderedLog);
  std::filesystem::remove(diffLimitConfig);

  const std::string lateStrictError = oneLogContents + "==12345== \n==0== Invalid write of size 4\n";
  passed &= runCliTest("CLI Diff Late Strict Baseline Error",
                       {"-k", "--strict", "--max-errors", "1", "--diff", "-", oneLog},
                       lateStrictError, "Error loading baseline: Strict mode", 1, "Diff Report");
  passed &= runCliTest("CLI Diff Late Strict Target Error",
                       {"-k", "--strict", "--max-errors", "1", "--diff", oneLog, oneLog, "-"},
                       lateStrictError, "Error loading target: -: Strict mode", 1, "Diff Report");
  passed &= testMarkdownPunctuation(oneLog);

  // The reports end with the counts of the whole run, also when there is nothing to report.
  const auto reportCounts = [&passed](const std::vector<std::string>& inputs, const std::string& lines,
                                      const std::string& blocks, const std::string& unique,
                                      const std::string& filtered) {
    for (const auto& [option, expected] : {std::pair<std::string, std::string>{
             "--html-report", "<h2>Statistics</h2><p>Lines Processed: " + lines + "</p><p>Blocks Found: " + blocks +
                                  "</p><p>Unique Errors: " + unique + "</p><p>Filtered Out: " + filtered +
                                  "</p></div></body></html>"},
             {"--markdown-report", "\n## Statistics\n\n- **Lines Processed**: " + lines + "\n- **Blocks Found**: " +
                                       blocks + "\n- **Unique Errors**: " + unique + "\n- **Filtered Out**: " +
                                       filtered + "\n"}}) {
      std::vector<std::string> args{"-k", "--exclude-type", "Invalid read", option, "/dev/stdout"};
      args.insert(args.end(), inputs.begin(), inputs.end());
      std::string report;
      passed &= runCliTest("CLI Report Counts " + option, args, "", expected, 0, "", true, &report);
      if (!report.ends_with(expected) || report.find("Statistics") != report.rfind("Statistics")) {
        std::cerr << "FAIL: CLI " << option << " with more than one end:\n" << report << "\n";
        passed = false;
      }
    }
  };
  reportCounts({oneLog, twoLog, oneLog, twoLog, oneLog}, "10", "5", "1", "3");
  reportCounts({"-"}, "0", "0", "0", "0");
  passed &= runCliTest("CLI Two Reports", {"-k", "--html-report", "/dev/null", "--markdown-report", "/dev/stdout", oneLog},
                       "", "# vglog-filter report\n");

  const std::string diffHtmlReport = "cli_invocations_diff.html";
  const std::string diffMdReport = "cli_invocations_diff.md";
  const std::string stdinConflict = "Error: Cannot use stdin for both the diff baseline and a target.\n";
  for (const std::vector<std::string>& targets : {std::vector<std::string>{}, {"-"}, {oneLog, "-"}}) {
    std::vector<std::string> args{"--diff", "-", "--html-report", diffHtmlReport, "--markdown-report", diffMdReport};
    args.insert(args.end(), targets.begin(), targets.end());
    std::string output;
    passed &= runCliTest("CLI Diff Shared Stdin", args, "", stdinConflict, 1, "Loading baseline", true, &output, 0);
    if (output != stdinConflict) {
      std::cerr << "FAIL: CLI Diff Shared Stdin expected only the conflict diagnostic\n" << output;
      passed = false;
    }
    for (const auto& report : {diffHtmlReport, diffMdReport}) {
      if (std::filesystem::remove(report)) {
        std::cerr << "FAIL: CLI Diff Shared Stdin created " << report << "\n";
        passed = false;
      }
    }
  }

  std::vector<std::string> endings = compressedEndings();
  endings.insert(endings.begin(), "");
  for (const auto& [option, report] : {std::pair<std::string, std::string>{"--html-report", diffHtmlReport},
                                       {"--markdown-report", diffMdReport}}) {
    for (const std::vector<std::string>& logs : {std::vector<std::string>{oneLog, twoLog}, {"--diff", oneLog, twoLog}}) {
      std::string plain;
      for (const std::string& suffix : endings) {
        const std::string name = "CLI Unpacked Report Equals the Plain One " + logs[0] + ' ' + report + suffix;
        std::vector<std::string> args{"-k", option, report + suffix};
        args.insert(args.end(), logs.begin(), logs.end());
        passed &= runCliTest(name, args, "", "Invalid write of size 4");
        const std::string content = suffix.empty() ? read_file_to_string(report) : read_pipe(openInputPipe(report + suffix));
        if (suffix.empty()) plain = content;
        if (content != plain || !plain.contains("Invalid write of size 4")) {
          std::cerr << "FAIL: " << name << "\n" << content << "\n";
          passed = false;
        }
        std::filesystem::remove(report + suffix);
      }
    }
  }

  const std::string emptyLog = "cli_invocations_diff_empty.log";
  std::ofstream{emptyLog};
  passed &= runCliTest("CLI Diff Regressions From Empty Baseline",
                       {"-k", "--max-errors", "1", "--diff", emptyLog, "--json", "--html-report", diffHtmlReport,
                        "--markdown-report", diffMdReport, oneLog, twoLog},
                       "", "\"totalNew\": 2,\n    \"totalFixed\": 0,\n    \"totalCommon\": 0,\n"
                           "    \"regressionRate\": 100,\n    \"fixRate\": 0\n");
  const std::string regressionHtml = read_file_to_string(diffHtmlReport);
  const std::string regressionMd = read_file_to_string(diffMdReport);
  if (!regressionHtml.contains("<h3>Diff Summary</h3>") ||
      !regressionHtml.contains("<td>New Errors</td><td>2</td><td>100.0%</td>") ||
      !regressionHtml.contains("<td>Fixed Errors</td><td>0</td><td>0.0%</td>") ||
      !regressionHtml.contains("<td>Common Errors</td><td>0</td><td>-</td>")) {
    std::cerr << "FAIL: CLI Diff Regressions From Empty Baseline HTML summary\n" << regressionHtml << "\n";
    passed = false;
  }
  if (!regressionMd.contains("| New Errors | 2 | 100.0% |\n| Fixed Errors | 0 | 0.0% |\n| Common Errors | 0 | - |\n")) {
    std::cerr << "FAIL: CLI Diff Regressions From Empty Baseline Markdown summary\n" << regressionMd << "\n";
    passed = false;
  }
  std::filesystem::remove(diffHtmlReport);
  std::filesystem::remove(diffMdReport);

  passed &= runCliTest("CLI Diff Of Empty Logs", {"-k", "--diff", emptyLog, "--json", emptyLog},
                       "", "\"regressionRate\": 0,\n    \"fixRate\": 0\n");
  {
    std::string diffText, failText;
    passed &= runCliTest("CLI Diff New Errors Without Fail On New", {"-k", "--diff", oneLog, twoLog},
                         "", "New Errors: 1\n", 0, "", true, &diffText);
    passed &= runCliTest("CLI Diff Fail On New Text", {"-k", "--diff", oneLog, "--fail-on-new", twoLog},
                         "", "New Errors: 1\n", 2, "", true, &failText);
    passed &= expect_text("CLI Diff Fail On New Text Output", failText, diffText);

    std::string diffJson, failJson;
    passed &= runCliTest("CLI Diff New Errors JSON Without Fail On New", {"-k", "--diff", oneLog, "--json", twoLog},
                         "", "\"totalNew\": 1,", 0, "", true, &diffJson);
    passed &= runCliTest("CLI Diff Fail On New JSON", {"-k", "--diff", oneLog, "--json", "--fail-on-new", twoLog},
                         "", "\"totalNew\": 1,", 2, "", true, &failJson);
    passed &= expect_text("CLI Diff Fail On New JSON Output", failJson, diffJson);

    std::string diffMdOut, failMdOut;
    passed &= runCliTest("CLI Diff New Errors Markdown Without Fail On New",
                         {"-k", "--diff", oneLog, "--markdown-report", diffMdReport, twoLog},
                         "", "New Errors: 1\n", 0, "", true, &diffMdOut);
    const std::string diffMd = read_file_to_string(diffMdReport);
    passed &= runCliTest("CLI Diff Fail On New Markdown",
                         {"-k", "--diff", oneLog, "--markdown-report", diffMdReport, "--fail-on-new", twoLog},
                         "", "New Errors: 1\n", 2, "", true, &failMdOut);
    const std::string failMd = read_file_to_string(diffMdReport);
    passed &= expect_text("CLI Diff Fail On New Markdown Output", failMdOut, diffMdOut);
    passed &= expect_text("CLI Diff Fail On New Markdown Report", failMd, diffMd);
    std::filesystem::remove(diffMdReport);

    const std::string diffConfig = "cli_invocations_diff.json";
    std::ofstream(diffConfig) << "{}";
    passed &= runCliTest("CLI Diff Fail On New Two Errors With Config",
                         {"-k", "--config", diffConfig, "--diff", emptyLog, "--fail-on-new", oneLog, twoLog},
                         "", "New Errors: 2\nFixed Errors: 0\n", 2);
    std::filesystem::remove(diffConfig);
    passed &= runCliTest("CLI Diff Fail On New Only Fixed", {"-k", "--diff", oneLog, "--fail-on-new", emptyLog},
                         "", "New Errors: 0\nFixed Errors: 1\n", 0);
    passed &= runCliTest("CLI Diff Fail On New No Difference", {"-k", "--diff", oneLog, "--fail-on-new", oneLog},
                         "", "New Errors: 0\nFixed Errors: 0\n", 0);
    passed &= runCliTest("CLI Diff Fail On New Unreadable Baseline",
                         {"-k", "--diff", "cli_invocations_missing.log", "--fail-on-new", oneLog},
                         "", "Error loading baseline:", 1, "Diff Report");
    std::string noDiffErr;
    passed &= runCliTest("CLI Fail On New Without Diff", {"-k", "--fail-on-new", oneLog},
                         "", "--diff", 1, "Invalid read", true, &noDiffErr);
    passed &= expect_text("CLI Fail On New Without Diff Message", noDiffErr, "Error: --fail-on-new requires --diff\n");
    passed &= runCliTest("CLI Diff Fail On New Interrupted", {"-k", "--diff", oneLog, "--fail-on-new", "-"},
                         twoLogContents, "Loading baseline: ", 130, "Diff Report", true, nullptr, SIGTERM);

    const int fullDiskStatus = std::system(
        ("\"" + programPath + "\" --diff " + oneLog + " --fail-on-new " + twoLog + " > /dev/full 2> /dev/null").c_str());
    if (!WIFEXITED(fullDiskStatus) || WEXITSTATUS(fullDiskStatus) != 1) {
      std::cerr << "FAIL: CLI Diff Fail On New Full Disk (status " << fullDiskStatus << ")\n";
      passed = false;
    } else {
      TEST_PASS("CLI Diff Fail On New Full Disk");
    }
  }
  std::filesystem::remove(emptyLog);
  passed &= runCliTest("CLI First Missing Source Across Files", {"--context", "1", oneLog, twoLog}, "",
                       "Warning: No source context: f.c is not in the current directory.\n", 0,
                       "Warning: No source context: g.c");
  passed &= runCliTest("CLI Missing Source Named Like A Command", {"--context", "1"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f\r::error::x.c:1)\n",
                       "Warning: No source context: f is not in the current directory.\n");
  std::string outside;
  passed &= runCliTest("CLI Warns Once for Source Context Outside Cwd", {"-k", "--context", "1", "-"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (/etc/passwd:1)\n"
                       "==12345== Invalid write of size 4\n==12345==    at 0x2: g (/etc/group:1)\n",
                       "Warning: Skipping source context outside the current directory (/etc/passwd).",
                       0, "> Context:", true, &outside);
  if (outside.find("Warning:") != outside.rfind("Warning:") || !outside.contains("g (/etc/group:1)")) {
    std::cerr << "FAIL: CLI Context Outside Cwd expected two entries and one warning\n" << outside;
    passed = false;
  }
  std::filesystem::create_directory(".cli_invocations_hidden");
  for (const std::string hidden : {".cli_invocations_hidden.c", ".cli_invocations_hidden/a.c"}) {
    std::ofstream(hidden) << "secret\n";
    passed &= runCliTest("CLI No Source Context From A Hidden File", {"-k", "--context", "1", "--detailed-json"},
                         "==1== Invalid read of size 4\n==1==    at 0x1: f (" + hidden + ":1)\n",
                         "Warning: Skipping source context in a hidden file (" + hidden + ").", 0, "secret");
    std::filesystem::remove(hidden);
  }
  std::filesystem::remove(".cli_invocations_hidden");
  passed &= runCliTest("CLI IPv6 TCP Address", {"-k", "tcp://[::1]:1"}, "", "tcp://[::1]:1", 1,
                       "dangerous characters");
  passed &= runCliTest("CLI TCP Port 65535", {"-k", "tcp://255.255.255.255:65535"}, "", "Cannot connect to ", 1,
                       "Invalid address");
  passed &= testLiveTcpInput(false, false);
  passed &= testLiveTcpInput(true, false);
  passed &= testLiveTcpInput(false, true);

  for (const std::string option : {"-o", "--html-report", "--markdown-report", "--csv-output", "--yaml-output",
                                   "--stats-json", "--dump-config"}) {
    const std::string name = "CLI " + option + " Conflicts with Input";
    passed &= runCliTest(name, {option, oneLog, oneLog}, "", "'" + oneLog + "' is also an input", 1);
    passed &= expect_text(name, read_file_to_string(oneLog), oneLogContents);
  }
  for (const std::string option : {"--html", "--markdown", "--csv", "--yaml", "--stats-j", "--dump"}) {
    const std::string name = "CLI Shortened Name " + option;
    passed &= runCliTest(name, {option, oneLog}, "", "'" + option + "' is not the full name, and this option writes to '" + oneLog + "'", 1);
    passed &= expect_text(name, read_file_to_string(oneLog), oneLogContents);
  }
  // getopt_long would write to the files n, n-array and utput.
  for (const std::string option : {"-json", "-json-array", "-output", "-output=a.log"}) {
    passed &= runCliTest("CLI One Dash " + option, {option, oneLog}, "", "' needs two dashes, '-" + option.substr(0, option.find('=')) + "'", 1);
  }
  passed &= runCliTest("CLI Short Option With A Value", {"-kd1", "-m", "_json", oneLog}, "", "");
  passed &= runCliTest("CLI Shortened Name With A Value", {"--csv=/dev/null", oneLog}, "", "");
  std::filesystem::remove("a copy.log"); // of a run that was stopped here
  std::filesystem::create_hard_link(oneLog, "a copy.log");
  passed &= runCliTest("CLI Hard Link", {"-o", oneLog, "a copy.log"}, "", "'" + oneLog + "' is also an input", 1);
  passed &= expect_text("CLI Hard Link", read_file_to_string(oneLog), oneLogContents);
  std::filesystem::remove("a copy.log");

  for (const std::string& command : {" -o " + oneLog, " --diff - --html-report " + oneLog + ' ' + twoLog, " -k --max-errors 1 >> " + oneLog,
                                     " --diff " + twoLog + " --html-report " + oneLog + ' ' + twoLog + " >> " + oneLog,
                                     " -k --csv-output " + oneLog + ' ' + twoLog + " >> " + oneLog}) {
    const bool refused = std::system(("\"" + programPath + "\"" + command + " < " + oneLog + " 2> /dev/null").c_str()) != 0;
    passed &= expect_text("CLI Output Over A Redirected File" + command, refused ? read_file_to_string(oneLog) : "", oneLogContents);
  }
  for (const std::string& command : {oneLog, "--csv-output " + oneLog + ' ' + twoLog}) {
    passed &= std::system(("\"" + programPath + "\" " + command + " >> " + oneLog + " 2> " + closedCsv).c_str()) != 0;
    passed &= expect_text("CLI Name Of A Redirected File", read_file_to_string(closedCsv),
                          "Error: The output file '" + oneLog + "' is also an input or another output\n");
  }
  // With -o nothing goes to standard output, and a comparison has read both logs before it writes.
  std::filesystem::copy_file(oneLog, closedCsv, std::filesystem::copy_options::overwrite_existing);
  std::string difference;
  passed &= runCliTest("CLI Diff To Append", {"--diff", twoLog, oneLog}, "", "", 0, "", false, &difference);
  for (const std::string& command : {"-o " + twoLog + ".out " + closedCsv, "--diff " + twoLog + ' ' + closedCsv}) {
    if (std::system(("\"" + programPath + "\" " + command + " >> " + closedCsv + " 2> /dev/null").c_str()) != 0) {
      std::cerr << "FAIL: CLI Harmless Redirection " << command << '\n';
      passed = false;
    }
  }
  std::filesystem::remove(twoLog + ".out");
  passed &= expect_text("CLI Harmless Redirection", read_file_to_string(closedCsv), oneLogContents + difference);
  if (std::system(("\"" + programPath + "\" --dump-config /dev/stdout > " + closedCsv).c_str()) != 0) {
    std::cerr << "FAIL: CLI Dump Config Into A Redirected File\n";
    passed = false;
  }
  std::filesystem::remove(closedCsv);
  passed &= runCliTest("CLI Dump Config Beside Equal Outputs", // only the dump is written
                       {"--dump-config", "/dev/stdout", "-o", "x", "--rotate-size-mb", "1", "--csv-output", "x", "--yaml-output", "x.1"},
                       "", R"("rotateSizeMb":1)");

  const std::string sharedReport = "cli_invocations_shared_report";
  for (const std::string option : {"--html-report", "--dump-config"}) {
    passed &= runCliTest("CLI " + option + " Shares a Destination",
                         {option, sharedReport, "--markdown-report", "./" + sharedReport, oneLog},
                         "", sharedReport, 1);
    if (std::filesystem::remove(sharedReport)) {
      std::cerr << "FAIL: CLI " << option << " created a shared output\n";
      passed = false;
    }

    const std::string name = "CLI " + option + " Conflicts with Diff Baseline";
    passed &= runCliTest(name, {"--diff", oneLog, option, oneLog, twoLog}, "", oneLog, 1, "Loading baseline");
    passed &= expect_text(name, read_file_to_string(oneLog), oneLogContents);
  }

  std::filesystem::remove(oneLog);
  std::filesystem::remove(twoLog);

  const std::string fullDisk = "cli_invocations_full";
  std::filesystem::remove(fullDisk);
  std::filesystem::create_symlink("/dev/full", fullDisk);
  passed &= runCliTest("CLI Full Disk", {"-k", "-o", fullDisk},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (" +
                           std::string(100000, 'f') + ".c:1)\n",
                       "No space left on device", 1, "Failed to write");
  const std::string statsConfig = "cli_invocations_stats.json";
  std::ofstream(statsConfig) << "{\"statsFile\": \"" << fullDisk << "\"}";
  passed &= runCliTest("CLI Full Disk Statistics", {"-k", "--config", statsConfig}, "",
                       "Error: Failed to write " + fullDisk + '\n', 1);
  passed &= runCliTest("CLI Two Full Disks", {"-k", "--stats-json", fullDisk, "--html-report", "/dev/full"}, "",
                       "Error: Failed to write /dev/full\nError: Failed to write " + fullDisk + '\n', 1);
  passed &= runCliTest("CLI Full Disk And Missing Folder", {"-k", "--html-report", "/dev/full", "--markdown-report", "no/such/folder"},
                       "", "Error: Failed to open file: no/such/folder: No such file or directory\nError: Failed to write /dev/full\n", 1);
  passed &= runCliTest("CLI Report Beside A Full Disk", {"-k", "--config", statsConfig, "--html-report", "/dev/stdout"},
                       "", "<h2>Statistics</h2>", 1);
  std::filesystem::remove(statsConfig);
  std::filesystem::remove(fullDisk);
  passed &= runCliTest("CLI Annotation Without File", {"-k", "--github-actions"},
                       "==1== Invalid read of size 4\n",
                       "::error title=Invalid read of size 4::", 0, "::error,title=");
  passed &= runCliTest("CLI Annotation Skips Summary", {"-k", "--github-actions"},
                       "==1== HEAP SUMMARY:\n", "HEAP SUMMARY:", 0, "::error");
  const std::string workerRead = "==1== Thread 2 pool worker:\n" + maxErrRead;
  passed &= runCliTest("CLI Named Thread Annotation", {"-k", "--github-actions", "--color=always"},
                       workerRead,
                       "::error file=f.c,line=1,title=Invalid read of size 4::==1== Invalid read of size 4\n"
                       "==1== Thread 2 pool worker:\n\033[31m==1== Invalid read of size 4\033[0m\n"
                       "\033[32m==1==    f (f.c:1)\033[0m\n");
  passed &= runCliTest("CLI Named Thread Color", {"-k", "--color=always"}, workerRead,
                       "==1== Thread 2 pool worker:\n\033[31m==1== Invalid read of size 4\033[0m\n",
                       0, "\033[31m==1== Thread");
  passed &= runCliTest("CLI Verbose Thread CRLF", {"-k", "-v", "--github-actions", "--color=always"},
                       "==1== Thread 2:\r\n==1== Invalid read at 0x1\r\n==1==    at 0x2: g (g.c:3)\r\n",
                       "::error file=g.c,line=3,title=Invalid read at 0x1::==1== Invalid read at 0x1\n"
                       "==1== Thread 2:\r\n\033[31m==1== Invalid read at 0x1\r\033[0m\n"
                       "\033[32m==1==    at 0x2: g (g.c:3)\r\033[0m\n");
  passed &= runCliTest("CLI Timestamped Thread Annotation", {"-k", "--github-actions"},
                       "==00:00:00:01.234 7== Thread 2:\n==00:00:00:01.235 7== Invalid write\n",
                       "::error title=Invalid write::==00:00:00:01.235 7== Invalid write\n"
                       "==00:00:00:01.234 7== Thread 2:\n");
  passed &= runCliTest("CLI Inline Thread Annotation", {"-k", "--github-actions", "--color=always"},
                       "==1== Thread 2: Invalid read\n==1==    at 0x1: f (f.c:1)\n",
                       "::error file=f.c,line=1,title=Invalid read::==1== Thread 2: Invalid read\n"
                       "\033[31m==1== Thread 2: Invalid read\033[0m\n\033[32m==1==    f (f.c:1)\033[0m\n");

  const std::string asanCommands =
      "==7==ERROR: AddressSanitizer: SEGV\rhere\r\n"
      "::warning::body\r\ntext ::ordinary\n\t ::notice::    #0 0x1 in f f.c:1\n";
  passed &= runCliTest("CLI GitHub ASan Body", {"-k", "--github-actions"}, asanCommands,
                       "SEGV\rhere\r\n|::warning::body\r\ntext ::ordinary\n\t |::notice::");
  passed &= runCliTest("CLI GitHub ASan Colors", {"-k", "--github-actions", "--color=always"},
                       asanCommands,
                       "::error file=f.c,line=1,title=SEGV::==7==ERROR: AddressSanitizer: SEGV%0Dhere\n"
                       "\033[31m==7==ERROR: AddressSanitizer: SEGV\rhere\r\033[0m\n"
                       "|::warning::body\r\ntext ::ordinary\n\033[32m\t |::notice::    #0 0xADDR in f f.c:1\033[0m\n");
  passed &= runCliTest("CLI GitHub Raw Lines", {"-k", "--github-actions"},
                       "==7==ERROR: LeakSanitizer: detected memory leaks\n::warning::raw\n  ::error::raw\r\n",
                       "detected memory leaks\n|::warning::raw\n  |::error::raw\r\n", 0, "::error title=");
  // GitHub's runner ends a line at a '\r' too, and it skips blanks of every kind.
  for (const std::string blank : {"\r", "\v", "text\r\t", "\xC2\xA0", "\xE3\x80\x80"}) {
    passed &= runCliTest("CLI GitHub Hidden Command", {"-k", "--github-actions"},
                         "==7==ERROR: AddressSanitizer: SEGV\n" + blank + "::notice::x\n    #0 0x1 in f f.c:1\n",
                         "SEGV\n" + blank + "|::notice::x\n");
  }
  passed &= runCliTest("CLI GitHub Command In Headline", {"-k", "-p", "--github-actions"},
                       "==1== Invalid read of size 4\r::notice::x\n==1==    at 0x1: f (f.c:1)\n",
                       "==1== Invalid read of size 4\r|::notice::x\n==1==    f (f.c:1)\n", 0, "\r::");
  passed &= runCliTest("CLI GitHub Command In Summary", {"-k", "-p", "--github-actions"},
                       "==7==ERROR: AddressSanitizer: SEGV\n    #0 0x1 in f f.c:1\nSUMMARY: AddressSanitizer: SEGV\r::notice::x\n",
                       "  1: SEGV\n", 0, "\r::");
  passed &= runCliTest("CLI Plain ASan Body", {"-k"}, asanCommands,
                       "SEGV\rhere\r\n::warning::body\r\ntext ::ordinary\n\t ::notice::", 0, "|::");
  passed &= runCliTest("CLI GitHub JSON Body", {"-k", "--github-actions", "--json"}, asanCommands,
                       R"(SEGV\rhere\r\n::warning::body\r\ntext ::ordinary\n\t ::notice::)", 0, "|::");
  passed &= runCliTest("CLI Color Green Frame", {"-k", "--color=always"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n",
                       "\033[32m==1==    f (f.c:1)\033[0m");
  passed &= runCliTest("CLI Color Verbose Green Frame", {"-k", "-v", "--color=always"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n",
                       "\033[32m==1==    at 0x1: f (f.c:1)\033[0m");
  passed &= runCliTest("CLI Color Frame With CRLF", {"-k", "-v", "--color=always"},
                       "==1== Invalid read of size 4\r\n==1==    at 0x1: f (f.c:1)\r\n",
                       "\033[32m==1==    at 0x1: f (f.c:1)\r\033[0m");

  passed &= testValgrindParagraphs();
  passed &= testPrimaryFrames();

  // Dump-config round trips and refused config files
  {
    const std::string dump1 = "cli_invocations_dump1.json";
    const std::string dump2 = "cli_invocations_dump2.json";
    const std::string dump3 = "cli_invocations_dump3.json";
    const std::string dump4 = "cli_invocations_dump4.json";
    const std::string supp1 = "cli_invocations_dump1.supp";
    const std::string supp2 = "cli_invocations_dump2.supp";
    const std::string rotOut = "cli_invocations_rot_out.log";
    const std::string badCfg = "cli_invocations_bad_cfg.json";
    std::ofstream(supp1) << "{\n  s1\n  Memcheck:Leak\n  fun:malloc\n}\n";
    std::ofstream(supp2) << "{\n  s2\n  Memcheck:Cond\n  fun:f\n}\n";

    passed &= runCliTest("CLI Dump Config Full Options",
                         {"-k", "-d", "3", "--unique", "--context", "2", "-m", "A", "-m", "B",
                          "--color=always", "--exclude-type", "X", "--include-stack", "m.*n",
                          "--exclude-pid", "7", "--max-errors", "5", "--min-severity", "Low",
                          "--after", "00:00:01", "--suppressions", supp1, "--rotate-size-mb", "2",
                          "-o", rotOut, "--dump-config", dump1},
                         "", "");
    passed &= runCliTest("CLI Dump Config Reload",
                         {"--config", dump1, "-o", rotOut, "--dump-config", dump2}, "", "");
    if (read_file_to_string(dump1) != read_file_to_string(dump2)) {
      std::cerr << "FAIL: CLI Dump Config round trip mismatch\n"
                << read_file_to_string(dump1) << "vs\n" << read_file_to_string(dump2) << "\n";
      passed = false;
    }
    passed &= runCliTest("CLI Dump Config With Extra CLI Options",
                         {"--config", dump1, "-o", rotOut, "-d", "4", "--exclude-type", "Y",
                          "--suppressions", supp2, "--dump-config", dump3},
                         "", "");
    passed &= runCliTest("CLI Dump Config Combined Reload",
                         {"--config", dump3, "-o", rotOut, "--dump-config", dump4}, "", "");
    if (read_file_to_string(dump3) != read_file_to_string(dump4) ||
        read_file_to_string(dump3).find(supp1 + "\",\"" + supp2) == std::string::npos) {
      std::cerr << "FAIL: CLI Dump Config combined round trip mismatch\n"
                << read_file_to_string(dump3) << "vs\n" << read_file_to_string(dump4) << "\n";
      passed = false;
    }

    const std::string excludeCfg = "cli_invocations_exclude_cfg.json";
    std::ofstream(excludeCfg) << R"({"exclude":{"types":["t"],"functions":["f"],"files":["vendor/"],"stack":["s"],)"
                                 R"("typesRegex":["r"],"functionsRegex":["q"],"pids":[9],"threads":[3]},)"
                                 R"("include":{"types":["u"],"functions":["g"],"files":["src/"],"stack":["v"],)"
                                 R"("typesRegex":["w"],"functionsRegex":["x"],"pids":[8],"threads":[5]}})";
    const std::string names = "cli_invocations_names.txt";
    std::ofstream(names) << "N\n";
    passed &= runCliTest("CLI Dump Config Adds Exclude Options Once",
                         {"--config", excludeCfg, "--exclude-thread", "2", "--exclude-source", "generated/",
                          "--exclude-type", "T", "--exclude-function", "F", "--exclude-type-file", names,
                          "--exclude-function-file", names, "--exclude-stack", "S", "--exclude-type-rx", "R",
                          "--exclude-function-rx", "Q", "--exclude-pid", "4", "--dump-config", "/dev/stdout"},
                         "", R"("exclude":{"types":["t","T","N"],"functions":["f","F","N"],"files":["vendor/","generated/"],)"
                             R"("stack":["s","S"],"typesRegex":["r","R"],"functionsRegex":["q","Q"],"pids":[9,4],"threads":[3,2]})");
    passed &= runCliTest("CLI Dump Config Adds Include Options Once",
                         {"--config", excludeCfg, "--include-type", "T", "--include-function", "F", "--include-type-file", names,
                          "--include-function-file", names, "--include-source", "C", "--include-stack", "S", "--include-type-rx",
                          "R", "--include-function-rx", "Q", "--include-pid", "4", "--include-thread", "2",
                          "--dump-config", "/dev/stdout"},
                         "", R"("include":{"types":["u","T","N"],"functions":["g","F","N"],"files":["src/","C"],)"
                             R"("stack":["v","S"],"typesRegex":["w","R"],"functionsRegex":["x","Q"],"pids":[8,4],"threads":[5,2]})");
    std::filesystem::remove(names);
    std::filesystem::remove(excludeCfg);

    std::ofstream(badCfg) << R"({"jobs":-1})";
    passed &= runCliTest("CLI Refused Negative Jobs", {"-k", "--config", badCfg}, "", "jobs", 1);
    passed &= runCliTest("CLI Dump Config Refuses Bad Time",
                         {"--after", "bad-time", "--dump-config", dump4}, "", "Invalid time 'bad-time' (--after, timeAfter)", 1);
    passed &= runCliTest("CLI Names The Bad Time",
                         {"--after", "00:01", "--before", "25"}, "", "Invalid time '25' (--before, timeBefore)", 1);
    passed &= runCliTest("CLI Dump Config Refuses Conflicting PIDs",
                         {"--include-pid", "7", "--exclude-pid", "7", "--dump-config", dump4},
                         "", "PID 7", 1);
    if (read_file_to_string(dump4) != read_file_to_string(dump3)) {
      std::cerr << "FAIL: CLI Refused Dump Config changed the file\n";
      passed = false;
    }
    passed &= runCliTest("CLI Dump Config Full Disk", {"--dump-config", "/dev/full"}, "",
                         "Error: Failed to write /dev/full\n", 1);
    const std::string fullGz = "cli_invocations_full.gz";
    std::filesystem::remove(fullGz);
    std::filesystem::create_symlink("/dev/full", fullGz);
    passed &= runCliTest("CLI Dump Config Full Disk Compressed", {"--dump-config", fullGz}, "",
                         "Error: Failed to write " + fullGz + '\n', 1);
    std::filesystem::remove(fullGz);

    passed &= runCliTest("CLI Verbose Dump Config", {"-v", "--dump-config", dump1}, "", "");
    const std::string verboseDump = read_file_to_string(dump1);
    if (!verboseDump.contains(R"("verbose":true)") || !verboseDump.contains(R"("scrubRaw":false)")) {
      std::cerr << "FAIL: CLI Verbose Dump Config\n" << verboseDump << "\n";
      passed = false;
    }

    std::filesystem::remove(dump1);
    std::filesystem::remove(dump2);
    std::filesystem::remove(dump3);
    std::filesystem::remove(dump4);
    std::filesystem::remove(supp1);
    std::filesystem::remove(supp2);
    std::filesystem::remove(rotOut);
    std::filesystem::remove(badCfg);
  }

  passed &= testOnlyErrorsCount();
  passed &= testTerminal();
  passed &= testKeptProcesses();
  passed &= testDiffLists();
  passed &= testConfigReload();
  passed &= testStatsMemoryAndRotation();
  if (passed) {
    std::cout << "All CLI invocation tests passed.\n";
    return 0;
  }
  return 1;
}
