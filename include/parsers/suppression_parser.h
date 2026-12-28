#pragma once

#include "filter_config.h"
#include <string>
#include <string_view>

class SuppressionParser {
public:
    /**
     * @brief Appends the Memcheck and CoreError rules of a Valgrind suppression file.
     * @param path Path to the suppression file.
     * @param config The FilterConfig object to update.
     * @throws std::runtime_error If the file cannot be opened or read.
     */
    static void parseFile(const std::string& path, FilterConfig& config);

    /**
     * @brief Parses a raw string content of a suppression file.
     * @param name Stands in the warnings about faulty rules, as NAME:LINE.
     */
    static void parseContent(std::string_view content, FilterConfig& config,
                             const std::string& name = "suppressions");
};
