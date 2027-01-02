// Records every memory fault and fatal signal in a mapped file, which outlives the process however
// it dies. tools/read_blackbox.py prints it.
#pragma once

#include <filesystem>

namespace blackbox {

/**
 * Creates <folder>/blackbox-<time>.bin and puts the recorder in front of all signal handlers.
 * `watch` adds a process that traces this one, for deaths that no handler sees. It is slow.
 */
void Install(const std::filesystem::path& folder, bool watch = false);

/** Refreshes the module list and notes threads that block SIGSEGV. Call about once a second. */
void Refresh();

}  // namespace blackbox
