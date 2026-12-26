#pragma once
#include "options.h"

class ConfigLoader {
public:
  // Returns false, leaving the options unchanged, when the file cannot be read or parsed.
  static bool load(Options& opt);
};
