#include "json/json_parser.h"
#include "test_helpers.h"
#include <cstring>
#include <fcntl.h>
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

// Helper to run vglog-filter in a subprocess and capture stdout (and stderr when mergeStderr is true).
// The test fails if the output contains the forbidden text (empty: not checked).
bool runCliTest(const std::string& testName, const std::vector<std::string>& args,
                const std::string& input, const std::string& expectedFragment,
                int expectedExit = 0, const std::string& forbidden = "",
                bool mergeStderr = true, std::string* capturedOutput = nullptr) {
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
    if (mergeStderr) {
      dup2(STDOUT_FILENO, STDERR_FILENO);
    } else {
      int devNull = open("/dev/null", O_WRONLY);
      if (devNull != -1) {
        dup2(devNull, STDERR_FILENO);
        close(devNull);
      }
    }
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
    if (capturedOutput != nullptr) {
      *capturedOutput = actualOutput;
    }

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
  std::ofstream(maxErrFile1) << maxErrRead << maxErrWrite4;
  std::ofstream(maxErrFile2) << maxErrWrite8 << maxErrWrite16;
  std::ofstream(maxErrConfig) << R"({"jobs": 4})";
  passed &= runCliTest("CLI Max Errors Stops Before Next Input",
                       {"-k", "-p", "--config", maxErrConfig, "--max-errors", "1",
                        "--exclude-type", "Invalid read", maxErrFile1, maxErrFile2},
                       "", "Lines Read:      4\n", 0, "Invalid write of size 8");
  passed &= runCliTest("CLI Max Errors Across Inputs",
                       {"-k", "--config", maxErrConfig, "--max-errors", "2",
                        "--exclude-type", "Invalid read", maxErrFile1, maxErrFile2},
                       "", "Invalid write of size 8", 0, "Invalid write of size 16");
  std::filesystem::remove(maxErrFile1);
  std::filesystem::remove(maxErrFile2);
  std::filesystem::remove(maxErrConfig);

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
  std::ofstream(secondMarkedFile) << trimmed << marker << keptSecond;
  std::ofstream(trimConfig) << R"({"jobs": 4})";

  passed &= runCliTest("CLI Trim File", {firstMarkedFile}, "", "keptFirst (f.c:2)", 0, "trimmed");
  passed &= runCliTest("CLI Trim Pipe", {"-v", "--config", trimConfig}, markedLog + keptSecond,
                       keptFirst + "\n" + keptSecond, 0, "trimmed");
  const std::string trimmedStats = "Lines Read:      2\nBytes Processed: " +
                                   std::to_string(keptFirst.size()) + "\nBlocks Found:    1\n";
  passed &= runCliTest("CLI Trim File Stats", {"-p", firstMarkedFile}, "", trimmedStats);
  passed &= runCliTest("CLI Trim Pipe Stats", {"-p"}, markedLog, trimmedStats);
  passed &= runCliTest("CLI Keep Debug Info", {"-k", "-p"}, markedLog, "Blocks Found:    4\n");
  passed &= runCliTest("CLI Trim Two Files", {"-v", firstMarkedFile, secondMarkedFile}, "",
                       keptFirst + "\n" + keptSecond, 0, "trimmed");

  std::ofstream(secondMarkedFile) << trimmed << "Successfully downloaded debug info";
  passed &= runCliTest("CLI Final Marker Without Newline", {secondMarkedFile}, "", "", 0,
                       "trimmed");

  const std::string invalidBlock = "==0== Invalid read of size 4\n==0==    at 0x1: invalid (f.c:4)\n";
  passed &= runCliTest("CLI Trim Pipe Strict Error", {"--strict", "--config", trimConfig},
                       markedLog + invalidBlock, "keptFirst (f.c:2)", 1, "trimmed");
  passed &= runCliTest("CLI Trim Pipe Long Line", {},
                       markedLog + keptSecond + std::string(1024 * 1024 + 1, 'x') + '\n',
                       "keptFirst (f.c:2)", 1, "keptSecond");

  std::string largeLog;
  for (int i = 0; i < 1500; ++i) {
    largeLog += keptFirst;
  }
  passed &= runCliTest("CLI Large Unmarked Pipe", {"-s", "-p", "-o", firstMarkedFile}, largeLog,
                       "Blocks Found:    1500\n");
  passed &= runCliTest("CLI Large Unmarked File", {"-p", firstMarkedFile}, "",
                       "Blocks Found:    1500\n");
  std::filesystem::remove(firstMarkedFile);
  std::filesystem::remove(secondMarkedFile);
  std::filesystem::remove(trimConfig);

  const std::string progressFile = "cli_invocations_progress.log";
  {
    std::ofstream out(progressFile);
    const std::string line(1023, 'x');
    for (int i = 0; i < 3072; ++i)
      out << line << '\n';
  }
  const std::string progressPrefix = "\rProcessing " + progressFile + ": ";
  passed &= runCliTest("CLI File Progress", {"-k", "-p", progressFile}, "",
                       progressPrefix + "33% (1/3 MB)" + progressPrefix + "66% (2/3 MB)" +
                       progressPrefix + "100% (3/3 MB)\n", 0, "100% (3/3 MB)" + progressPrefix);
  passed &= runCliTest("CLI Trimmed Pipe Progress", {"-p"},
                       std::string(1'000'000, 'x') + '\n' + std::string(100'000, 'x') + '\n' + marker,
                       "\rProcessing -: 1 MB\rProcessing -: 1 MB\n");
  std::filesystem::remove(progressFile);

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
  passed &= runCliTest("CLI Trim Pipe Starts Over", {},
                       asanLog + marker + "==5== Error\n==5==    at 0x1: f (f.c:1)\n", "==5== Error\n");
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
                       asanDoubleFreeA, ",7,,double-free," + sourceFile + ",5,\"f(int, char*)\",", 0,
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
                       asanBadFreeB, ",8,,bad-free,src/other.c,9,g(void*),", 0, ",attempting,");
  passed &= runCliTest("CLI Real ASan Color Nameless Frame", {"-k", "--color=always"},
                       asanDoubleFreeA,
                       "\033[32m    #0 0xADDR  (/usr/lib/libasan.so.8+0xADDR) (BuildId: b8a42410)\033[0m");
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

  const std::string oneLog = "cli_invocations_one.log";
  const std::string twoLog = "cli_invocations_two.log";
  std::ofstream(oneLog) << "==12345== Invalid read of size 4\n==12345==    at 0x1: f (f.c:1)\n";
  std::ofstream(twoLog) << "==12345== Invalid write of size 4\n==12345==    at 0x2: g (g.c:2)\n";

  const std::string absGz = std::filesystem::absolute("cli_invocations_one.log.gz").string();
  passed &= runCliTest("CLI Refused Second Gz Path", {"-k", oneLog, absGz}, "",
                       "Absolute paths are not allowed", 1);
  passed &= runCliTest("CLI Refused Diff Baseline Gz", {"-k", "--diff", absGz, oneLog}, "",
                       "Absolute paths are not allowed", 1);
  passed &= runCliTest("CLI Stdin Then File", {"-k", "-", oneLog}, "", "Invalid read of size 4");
  passed &= runCliTest("CLI File Then Stdin", {"-k", oneLog, "-"},
                       "==12345== Invalid write of size 8\n==12345==    at 0x3: h (h.c:3)\n",
                       "Invalid write of size 8");
  passed &= runCliTest("CLI Diff Two Target Files", {"-k", "--diff", oneLog, oneLog, twoLog}, "",
                       "New Errors: 1");

  const auto readTextFile = [](const std::string& path) {
    std::ifstream ifs(path);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  };

  const std::string normalMdReport = "cli_invocations_normal.md";
  passed &= runCliTest("CLI Markdown Report Normal", {"-k", "--markdown-report", normalMdReport, oneLog},
                       "", "Invalid read of size 4");
  {
    const std::string md = readTextFile(normalMdReport);
    const bool ok = md.find("# Valgrind Analysis Report\n") != std::string::npos &&
                    md.find("\n\n| Type | PID:TID | Details |\n|---|---|---|\n") != std::string::npos &&
                    md.find("**Invalid read of size 4**") != std::string::npos &&
                    md.find("\\n") == std::string::npos;
    if (!ok) {
      std::cerr << "FAIL: CLI Markdown Report Normal content\n" << md << "\n";
      passed = false;
    }
    std::filesystem::remove(normalMdReport);
  }

  const std::string diffHtmlReport = "cli_invocations_diff.html";
  const std::string diffMdReport = "cli_invocations_diff.md";
  std::string diffJsonStdout;
  passed &= runCliTest("CLI Diff JSON And Reports",
                       {"-k", "--diff", oneLog, "--json", "--html-report", diffHtmlReport,
                        "--markdown-report", diffMdReport, twoLog},
                       "", "\"newErrors\"", 0, "Loading baseline", false, &diffJsonStdout);
  {
    const auto parsedJson = json::Parser::parse(diffJsonStdout);
    if (!parsedJson || !parsedJson->isObject() || !parsedJson->objectVal.count("stats") ||
        !parsedJson->objectVal.count("newErrors")) {
      std::cerr << "FAIL: CLI Diff JSON stdout is not one valid JSON document\n"
                << diffJsonStdout << "\n";
      passed = false;
    }

    const std::string html = readTextFile(diffHtmlReport);
    const auto htmlSummary = html.find("Diff Summary");
    const auto htmlTbody = html.find("<tbody>");
    const auto htmlEntry = html.find("Invalid write of size 4");
    const auto htmlClose = html.find("</tbody></table>");
    if (htmlSummary == std::string::npos || htmlTbody == std::string::npos ||
        htmlEntry == std::string::npos || htmlClose == std::string::npos ||
        !(htmlSummary < htmlTbody && htmlTbody < htmlEntry && htmlEntry < htmlClose) ||
        html.find("Invalid read of size 4") != std::string::npos) {
      std::cerr << "FAIL: CLI Diff HTML report layout\n" << html << "\n";
      passed = false;
    }

    const std::string md = readTextFile(diffMdReport);
    const auto mdSummary = md.find("## Diff Summary");
    const auto mdTable = md.find("\n\n| Type | PID:TID | Details |\n|---|---|---|\n");
    const auto mdEntry = md.find("**Invalid write of size 4**");
    if (mdSummary == std::string::npos || mdTable == std::string::npos ||
        mdEntry == std::string::npos || !(mdSummary < mdTable && mdTable < mdEntry) ||
        md.find("\\n") != std::string::npos ||
        md.find("Invalid read of size 4") != std::string::npos) {
      std::cerr << "FAIL: CLI Diff Markdown report layout\n" << md << "\n";
      passed = false;
    }

    std::filesystem::remove(diffHtmlReport);
    std::filesystem::remove(diffMdReport);
  }

  const std::string diffEmptyHtml = "cli_invocations_diff_empty.html";
  const std::string diffEmptyMd = "cli_invocations_diff_empty.md";
  passed &= runCliTest("CLI Diff Empty Reports",
                       {"-k", "--diff", oneLog, "--html-report", diffEmptyHtml,
                        "--markdown-report", diffEmptyMd, oneLog},
                       "", "New Errors: 0");
  {
    const std::string html = readTextFile(diffEmptyHtml);
    const auto htmlSummary = html.find("Diff Summary");
    const auto htmlTbody = html.find("<tbody>");
    const auto htmlClose = html.find("</tbody></table>");
    if (htmlSummary == std::string::npos || htmlTbody == std::string::npos ||
        htmlClose == std::string::npos || !(htmlSummary < htmlTbody && htmlTbody < htmlClose)) {
      std::cerr << "FAIL: CLI Diff Empty HTML report layout\n" << html << "\n";
      passed = false;
    }

    const std::string md = readTextFile(diffEmptyMd);
    const auto mdSummary = md.find("## Diff Summary");
    const auto mdTable = md.find("\n\n| Type | PID:TID | Details |\n|---|---|---|\n");
    if (mdSummary == std::string::npos || mdTable == std::string::npos || !(mdSummary < mdTable)) {
      std::cerr << "FAIL: CLI Diff Empty Markdown report layout\n" << md << "\n";
      passed = false;
    }

    std::filesystem::remove(diffEmptyHtml);
    std::filesystem::remove(diffEmptyMd);
  }
  passed &= runCliTest("CLI Context Outside Cwd", {"-k", "--context", "1", "-"},
                       "==12345== Invalid read of size 4\n==12345==    at 0x1: f (/etc/passwd:1)\n",
                       "Warning:", 0, "> Context:");
  passed &= runCliTest("CLI IPv6 TCP Address", {"-k", "tcp://[::1]:1"}, "", "tcp://[::1]:1", 1,
                       "dangerous characters");

  std::filesystem::remove(oneLog);
  std::filesystem::remove(twoLog);

  const std::string fullDisk = "cli_invocations_full";
  std::filesystem::remove(fullDisk);
  std::filesystem::create_symlink("/dev/full", fullDisk);
  passed &= runCliTest("CLI Full Disk", {"-k", "-o", fullDisk},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (" +
                           std::string(100000, 'f') + ".c:1)\n",
                       "No space left on device", 1);
  std::filesystem::remove(fullDisk);
  passed &= runCliTest("CLI Annotation Without File", {"-k", "--github-actions"},
                       "==1== Invalid read of size 4\n",
                       "::error title=Invalid read of size 4::", 0, "::error,title=");
  passed &= runCliTest("CLI Annotation Skips Summary", {"-k", "--github-actions"},
                       "==1== HEAP SUMMARY:\n", "HEAP SUMMARY:", 0, "::error");
  passed &= runCliTest("CLI Color Green Frame", {"-k", "--color=always"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n",
                       "\033[32m==1==    f (f.c:1)\033[0m");
  passed &= runCliTest("CLI Color Verbose Green Frame", {"-k", "-v", "--color=always"},
                       "==1== Invalid read of size 4\n==1==    at 0x1: f (f.c:1)\n",
                       "\033[32m==1==    at 0x1: f (f.c:1)\033[0m");
  passed &= runCliTest("CLI Color Frame With CRLF", {"-k", "-v", "--color=always"},
                       "==1== Invalid read of size 4\r\n==1==    at 0x1: f (f.c:1)\r\n",
                       "\033[32m==1==    at 0x1: f (f.c:1)\r\033[0m");

  if (passed) {
    std::cout << "All CLI invocation tests passed.\n";
    return 0;
  }
  return 1;
}
