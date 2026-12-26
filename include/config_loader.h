#pragma once
#include "options.h"

class ConfigLoader {
public:
  // Throws std::runtime_error when the file cannot be read or holds anything that Options::dump() would not write.
  static void load(Options& opt);
};
