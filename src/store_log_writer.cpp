// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "store_log_writer.h"

void StoreLogWriter::writeEntry(const LogEntry& entry) {
    entries_.push_back(entry);
}

const std::vector<LogEntry>& StoreLogWriter::getEntries() const {
    return entries_;
}
