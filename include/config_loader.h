#pragma once
#include "options.h"

class ConfigLoader {
public:
  // Reads recognised settings and checks their JSON types.
  // Call Options::validate() after applying command-line overrides.
  static void load(Options& opt);
};
