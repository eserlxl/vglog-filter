#include "test_helpers.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int EXIT_COMMAND_NOT_FOUND = 127;
constexpr int READ_BUFFER_SIZE = 128;
} // namespace

// Helper to run vglog-filter in a subprocess and capture stdout and stderr together.
// The test fails if the output contains the forbidden text (empty: not checked).
bool runCliTest(const std::string& testName, const std::vector<std::string>& args,
                const std::string& input, const std::string& expectedFragment,
                int expectedExit = 0, const std::string& forbidden = "") {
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
    namespace fs = std::filesystem;
    std::string binPathStr;

    // Check potential locations
    const std::vector<std::string> searchPaths = {
        "./build/bin/vglog-filter", "./vglog-filter", "./bin/vglog-filter",
        "./bin/Debug/vglog-filter", "./bin/Release/vglog-filter",
        "../build-asan/bin/Debug/vglog-filter" // In case we are deep
    };

    bool found = false;
    for (const auto& p : searchPaths) {
      if (fs::exists(p)) {
        binPathStr = fs::absolute(p).string();
        found = true;
        break;
      }
    }

    if (!found) {
      std::cerr << "Child cannot find vglog-filter binary. Checked:\n";
      for (const auto& p : searchPaths) {
        std::cerr << "  " << p << "\n";
      }
      std::cerr << "CWD: " << fs::current_path() << "\n";
      exit(EXIT_COMMAND_NOT_FOUND);
    }

    // std::cerr << "DEBUG: Executing " << binPathStr << "\n";
    cArgs.push_back(binPathStr.c_str());
    for (const auto& arg : args) {
      cArgs.push_back(arg.c_str());
    }
    cArgs.push_back(nullptr);

    // Only here, so that the messages above still reach the test log.
    dup2(STDOUT_FILENO, STDERR_FILENO);
    execv(cArgs[0], const_cast<char* const*>(cArgs.data()));
    perror("execv");
    exit(EXIT_COMMAND_NOT_FOUND);
  } else { // Parent
    close(inputPipe[0]);
    close(outputPipe[1]);

    // Write input
    ssize_t written = write(inputPipe[1], input.data(), input.size());
    if (written < 0 || static_cast<size_t>(written) != input.size()) {
      perror("write");
      // If we fail to write input, the child might hang or fail.
      _exit(1);
    }
    close(inputPipe[1]); // Close to signal EOF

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

    if (WIFEXITED(status) && WEXITSTATUS(status) == expectedExit) {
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
      std::cerr << "FAIL: " << testName << " (exited with " << WEXITSTATUS(status) << ")\n";
      std::cerr << "  Actual output: " << actualOutput << "\n";
      return false;
    }
  }
}

int main() {
  bool passed = true;

  // Test 1: Max Errors
  // We send 4 errors, limit to 2.
  std::string inputErr = "==12345== Error\n==12345==    at main (m.c:1)\n";
  std::string input4Errs;
  for (int i = 0; i < 4; ++i)
    input4Errs += inputErr;

  std::string err1 = "==12345== ErrOne\n==12345==    at f (f.c:1)\n";
  std::string err2 = "==12345== ErrTwo\n==12345==    at f (f.c:1)\n";
  std::string err3 = "==12345== ErrThree\n==12345==    at f (f.c:1)\n";

  passed &= runCliTest("CLI Max Errors", {"-k", "--max-errors", "2"}, err1 + err2 + err3, "ErrTwo");

  // Test 2: Include Type
  // Use "Invalid read" to trigger standard block separation, append unique suffix for filtering
  passed &= runCliTest("CLI Include Type", {"-k", "--include-type", "KeepMe"},
                       "==12345== Invalid read KeepMe\n==12345==    at 0x1: f (f.c:1)\n"
                       "==12345== Invalid read DropMe\n==12345==    at 0x1: f (f.c:1)\n",
                       "KeepMe");

  const std::string addressLog =
      "==12345== Invalid read of size 4\n==12345==    at 0x4005B6: f (f.c:1)\n==12345== \n";
  passed &= runCliTest("CLI Verbose Addresses", {"-k", "-v"}, addressLog, addressLog);
  passed &= runCliTest("CLI Verbose JSON Address", {"-k", "-v", "--detailed-json"}, addressLog,
                       "\"address\":\"0x4005B6\"");
  passed &= runCliTest("CLI Default Addresses", {"-k"}, addressLog, "f (f.c:1)", 0, "0x4005B6");

  const std::string duplicateLog =
      "==12345== Invalid read first\n==12345==    at 0x1: f (f.c:1)\n"
      "==12345== Invalid read second\n==12345==    by 0x2: f (f.c:1)\n";
  passed &= runCliTest("CLI Unique Addresses", {"-k", "--unique"}, duplicateLog,
                       "Invalid read first", 0, "Invalid read second");
  passed &= runCliTest("CLI Verbose Unique Addresses", {"-k", "-v", "--unique"}, duplicateLog,
                       "Invalid read first", 0, "Invalid read second");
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
      "==12345== Invalid read of size 4\n==12345==    at 0x1: target (t.c:3)\n==12345== \n";
  passed &= runCliTest("CLI Suppression Leaves Other Kinds Unchanged",
                       {"-k", "-v", "--suppressions", suppressionFile}, unrelatedRead, unrelatedRead);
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
  std::filesystem::remove(suppressionFile);
  passed &= runCliTest("CLI Missing Suppression File", {"--suppressions", suppressionFile}, "",
                       "Could not open suppression file", 1);
  passed &= runCliTest("CLI Unreadable Suppression File", {"--suppressions", "."}, "",
                       "suppression file", 1);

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
  passed &= runCliTest("CLI Verbose ASan", {"-k", "-v", "--sanitizer", "asan"},
                       "==12345==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\n"
                       "    #0 0x5678 in f f.c:1\n",
                       "    #0 0x5678 in f f.c:1\n");

  const std::string sourceFile = "cli_invocations_source.c";
  const std::string asanLog =
      "=================================================================\n"
      "==7==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\n"
      "    #0 0x5678 in f " + sourceFile + ":5:10\n";
  passed &= runCliTest("CLI Auto ASan CSV", {"-k", "--csv-output", "/dev/stdout"}, asanLog,
                       ",7,,heap-buffer-overflow," + sourceFile + ",5,f,", 0, "ADDRR");
  passed &= runCliTest("CLI Auto ASan Annotation", {"-k", "--github-actions"}, asanLog,
                       "::error file=" + sourceFile + ",line=5,", 0, "UnknownAsanError");
  std::ofstream(sourceFile) << "\n\n\n\nint f(void) { return 0; }\n";
  passed &= runCliTest("CLI Auto ASan Context", {"-k", "--context", "1"}, asanLog,
                       "int f(void) { return 0; }");
  std::filesystem::remove(sourceFile);

  passed &= runCliTest("CLI YAML Output", {"-k", "--yaml-output", "/dev/stdout"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "- type: \"Invalid read of size 4\"");

  passed &= runCliTest("CLI Min Severity", {"-k", "--min-severity", "High"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "Invalid read");

  // Same place twice: without the time filter the first one would win and hide the second.
  passed &= runCliTest("CLI After", {"--after", "00:00:02", "--before", "00:00:03", "--unique"},
                       "==00:00:00:01.000 12345== Invalid read of size 1\n==00:00:00:01.000 12345==    at 0x1: f (f.c:1)\n"
                       "==00:00:00:02.500 12345== Invalid read of size 2\n==00:00:00:02.500 12345==    at 0x1: f (f.c:1)\n",
                       "Invalid read of size 2");

  passed &= runCliTest("CLI Missing File", {"nonexistent.log"}, "", "", 1);
  passed &= runCliTest("CLI Missing Compressed File", {"nonexistent.log.gz"}, "", "", 1);

  passed &= runCliTest("CLI Strict Valid", {"-k", "--strict"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "Invalid read of size 4");
  passed &= runCliTest("CLI Strict Invalid", {"-k", "--strict"},
                       "==0== Invalid read of size 4\n==0==    at 0x1: f (f.c:1)\n",
                       "Strict mode", 1);
  passed &= runCliTest("CLI Rotate Without Output", {"-k", "--rotate-size-mb", "1"}, "",
                       "requires output file", 1);

  // Refused options get no input: the program may be gone before the test could write it.
  passed &= runCliTest("CLI Trailing Text In Number", {"-k", "-d", "5x"}, "",
                       "Invalid integer: '5x'", 1);
  passed &= runCliTest("CLI Empty Include Pid", {"-k", "--include-pid", ""}, "",
                       "Value cannot be empty", 1);

  const std::string patternFile = "cli_invocations_patterns.txt";
  std::ofstream(patternFile) << "DropMe\r\n\r\n\n";
  passed &= runCliTest("CLI Pattern File Blank Line", {"-k", "--exclude-type-file", patternFile},
                       "==12345== Invalid read KeepMe\n==12345==    at 0x1: f (f.c:1)\n"
                       "==12345== Invalid read DropMe\n==12345==    at 0x1: f (f.c:1)\n",
                       "KeepMe", 0, "DropMe");
  std::filesystem::remove(patternFile);

  const std::string outputFile = "cli_invocations_output.txt";
  passed &= runCliTest("CLI Output File", {"-k", "-o", outputFile},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n",
                       "", 0, "DEBUG:");
  std::filesystem::remove(outputFile);

  // Test 3: Exclude Function
  passed &= runCliTest("CLI Exclude Function", {"-k", "--exclude-function", "bad"},
                       "==12345== Invalid read E\n==12345==    at 0x1: bad (f.c:1)\n"
                       "==12345== Invalid read E\n==12345==    at 0x1: good (f.c:1)\n",
                       "good");

  if (passed) {
    std::cout << "All CLI invocation tests passed.\n";
    return 0;
  }
  return 1;
}
