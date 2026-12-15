#pragma once

#include <memory>
#include <string>

#include "IndexData.h"

namespace minisearchturbo {

inline constexpr uint32_t kSnapshotFormatVersion = 1;

/**
 * Writes the binary snapshot of an index: its frozen arrays, 8-byte aligned, behind a header. Written to a
 * temporary file then renamed, so a reader never sees half a snapshot.
 */
void writeSnapshot(const IndexData& data, const std::string& path);

/**
 * Maps a snapshot in memory and checks it, so a corrupt file fails with an error and never reads out of
 * bounds. The arrays are used in place: loading costs one mmap and a pass over the offsets. The file must
 * not be rewritten in place while an index uses it (write elsewhere and rename, as writeSnapshot does):
 * a truncated mapping crashes with SIGBUS.
 */
std::shared_ptr<const IndexData> readSnapshot(const std::string& path);

} // namespace minisearchturbo
