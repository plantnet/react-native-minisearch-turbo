#include "Snapshot.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "Json.h"

namespace minisearchturbo {

namespace {

constexpr char kMagic[8] = {'M', 'S', 'T', 'U', 'R', 'B', 'O', '\0'};
constexpr uint32_t kEndianMarker = 0x01020304;

enum Section : uint32_t {
  kMeta,
  kFieldNames,
  kStoreFields,
  kAverageFieldLength,
  kAlive,
  kIdOffsets,
  kIdBlob,
  kStoredOffsets,
  kStoredBlob,
  kFieldLengths,
  kTermOffsets,
  kTermBlob,
  kPostingOffsets,
  kPostingSlots,
  kPostingFrequencies,
  kPostingFields,
  kSectionCount,
};

struct SectionEntry {
  uint64_t offset;
  uint64_t bytes;
};

struct Header {
  char magic[8];
  uint32_t formatVersion;
  uint32_t endianMarker;
  uint32_t fieldCount;
  uint32_t slotCount;
  uint32_t documentCount;
  uint32_t dirtCount;
  uint64_t termCount;
  uint64_t postingCount;
  uint32_t processTerm;
  uint32_t sectionCount;
  uint32_t nextId;
  uint32_t reserved;
  SectionEntry sections[kSectionCount];
};

static_assert(sizeof(Header) % 8 == 0, "the header keeps the sections 8-byte aligned");

[[noreturn]] void fail(const std::string& message) {
  throw std::runtime_error("MiniSearch snapshot: " + message);
}

std::string systemError(const std::string& action, const std::string& path) {
  return action + " " + path + ": " + std::strerror(errno);
}

class FileWriter {
 public:
  explicit FileWriter(const std::string& path) : file_(std::fopen(path.c_str(), "wb")) {
    if (file_ == nullptr) {
      fail(systemError("cannot create", path));
    }
  }
  ~FileWriter() {
    if (file_ != nullptr) {
      std::fclose(file_);
    }
  }
  FileWriter(const FileWriter&) = delete;
  FileWriter& operator=(const FileWriter&) = delete;

  void write(const void* bytes, size_t length) {
    if (length > 0 && std::fwrite(bytes, 1, length, file_) != length) {
      fail("write failed");
    }
    position_ += length;
  }

  void pad() {
    static constexpr char kZeros[8] = {};
    write(kZeros, (8 - position_ % 8) % 8);
  }

  uint64_t position() const { return position_; }

  void close(const std::string& path) {
    const bool isFlushed = std::fflush(file_) == 0 && fsync(fileno(file_)) == 0;
    const bool isClosed = std::fclose(file_) == 0;
    file_ = nullptr;
    if (!isFlushed || !isClosed) {
      fail(systemError("cannot write", path));
    }
  }

 private:
  FILE* file_;
  uint64_t position_ = 0;
};

struct MappedFile {
  void* address = nullptr;
  size_t length = 0;

  MappedFile() = default;
  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;
  ~MappedFile() {
    if (address != nullptr) {
      munmap(address, length);
    }
  }
};

std::string stringListJson(const std::vector<std::string>& list) {
  std::string json = "[";
  for (size_t i = 0; i < list.size(); ++i) {
    if (i > 0) {
      json.push_back(',');
    }
    writeJsonString(list[i], json);
  }
  json.push_back(']');
  return json;
}

std::vector<std::string> parseStringList(std::string_view json) {
  const JsonValue value = parseJson(json);
  if (!value.isArray()) {
    fail("invalid field list");
  }
  std::vector<std::string> list;
  for (const auto& item : value.items()) {
    if (!item.isString()) {
      fail("invalid field list");
    }
    list.push_back(item.asString());
  }
  return list;
}

template <typename T>
Span<T> sectionSpan(const char* base, const SectionEntry& entry, uint64_t expectedCount, const char* name) {
  // Compared by division first: a corrupt count must not wrap the multiplication around
  if (expectedCount > entry.bytes / sizeof(T) || entry.bytes != expectedCount * sizeof(T)) {
    fail(std::string("unexpected size of section ") + name);
  }
  return {reinterpret_cast<const T*>(base + entry.offset), static_cast<size_t>(expectedCount)};
}

void checkOffsets(const Span<uint64_t>& offsets, uint64_t total, const char* name) {
  if (offsets.size == 0 || offsets[0] != 0 || offsets[offsets.size - 1] != total) {
    fail(std::string("invalid offsets in section ") + name);
  }
  for (size_t i = 1; i < offsets.size; ++i) {
    if (offsets[i] < offsets[i - 1]) {
      fail(std::string("invalid offsets in section ") + name);
    }
  }
}

} // namespace

void writeSnapshot(const IndexData& data, const std::string& path) {
  const std::string temporaryPath = path + ".tmp";
  try {
    FileWriter writer(temporaryPath);
    Header header{};
    std::memcpy(header.magic, kMagic, sizeof(kMagic));
    header.formatVersion = kSnapshotFormatVersion;
    header.endianMarker = kEndianMarker;
    header.fieldCount = static_cast<uint32_t>(data.fieldCount());
    header.slotCount = data.slotCount;
    header.documentCount = data.documentCount;
    header.dirtCount = data.dirtCount;
    header.termCount = data.termCount();
    header.postingCount = data.postingSlots.size;
    header.processTerm = static_cast<uint32_t>(data.processTerm);
    header.sectionCount = kSectionCount;
    header.nextId = data.nextId;

    std::string meta = "{\"idField\":";
    writeJsonString(data.idField, meta);
    meta.push_back('}');
    const std::string fieldNames = stringListJson(data.fieldNames);
    const std::string storeFields = stringListJson(data.storeFields);
    const std::pair<const void*, uint64_t> sections[kSectionCount] = {
        {meta.data(), meta.size()},
        {fieldNames.data(), fieldNames.size()},
        {storeFields.data(), storeFields.size()},
        {data.averageFieldLength.data, data.averageFieldLength.size * sizeof(double)},
        {data.alive.data, data.alive.size},
        {data.idOffsets.data, data.idOffsets.size * sizeof(uint64_t)},
        {data.idBlob.data, data.idBlob.size},
        {data.storedOffsets.data, data.storedOffsets.size * sizeof(uint64_t)},
        {data.storedBlob.data, data.storedBlob.size},
        {data.fieldLengths.data, data.fieldLengths.size * sizeof(uint32_t)},
        {data.termOffsets.data, data.termOffsets.size * sizeof(uint64_t)},
        {data.termBlob.data, data.termBlob.size},
        {data.postingOffsets.data, data.postingOffsets.size * sizeof(uint64_t)},
        {data.postingSlots.data, data.postingSlots.size * sizeof(uint32_t)},
        {data.postingFrequencies.data, data.postingFrequencies.size * sizeof(uint32_t)},
        {data.postingFields.data, data.postingFields.size * sizeof(uint16_t)},
    };
    uint64_t offset = sizeof(Header);
    for (uint32_t i = 0; i < kSectionCount; ++i) {
      header.sections[i] = {offset, sections[i].second};
      offset += sections[i].second;
      offset += (8 - offset % 8) % 8;
    }
    writer.write(&header, sizeof(header));
    for (const auto& [bytes, length] : sections) {
      writer.write(bytes, static_cast<size_t>(length));
      writer.pad();
    }
    writer.close(temporaryPath);
  } catch (...) {
    std::remove(temporaryPath.c_str());
    throw;
  }
  if (std::rename(temporaryPath.c_str(), path.c_str()) != 0) {
    const std::string message = systemError("cannot move the snapshot to", path);
    std::remove(temporaryPath.c_str());
    fail(message);
  }
}

std::shared_ptr<const IndexData> readSnapshot(const std::string& path) {
  const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (descriptor < 0) {
    fail(systemError("cannot open", path));
  }
  struct stat status {};
  if (fstat(descriptor, &status) != 0) {
    const std::string message = systemError("cannot read", path);
    close(descriptor);
    fail(message);
  }
  const auto length = static_cast<size_t>(status.st_size);
  if (length < sizeof(Header)) {
    close(descriptor);
    fail("file too small");
  }
  auto mapped = std::make_shared<MappedFile>();
  mapped->address = mmap(nullptr, length, PROT_READ, MAP_PRIVATE, descriptor, 0);
  close(descriptor);
  if (mapped->address == MAP_FAILED) {
    mapped->address = nullptr;
    fail(systemError("cannot map", path));
  }
  mapped->length = length;
  const char* base = static_cast<const char*>(mapped->address);

  Header header{};
  std::memcpy(&header, base, sizeof(Header));
  if (std::memcmp(header.magic, kMagic, sizeof(kMagic)) != 0) {
    fail("not a snapshot file");
  }
  if (header.endianMarker != kEndianMarker) {
    fail("written on a machine of another byte order");
  }
  if (header.formatVersion != kSnapshotFormatVersion || header.sectionCount != kSectionCount) {
    fail("unsupported format version " + std::to_string(header.formatVersion));
  }
  if (header.processTerm > static_cast<uint32_t>(TermProcessor::None)) {
    fail("unknown term processor");
  }
  for (const auto& section : header.sections) {
    if (section.offset % 8 != 0 || section.offset < sizeof(Header) || section.offset > length ||
        section.bytes > length - section.offset) {
      fail("section out of bounds");
    }
  }

  auto data = std::make_shared<IndexData>();
  const auto& sections = header.sections;
  data->fieldNames = parseStringList(
      {base + sections[kFieldNames].offset, static_cast<size_t>(sections[kFieldNames].bytes)});
  data->storeFields = parseStringList(
      {base + sections[kStoreFields].offset, static_cast<size_t>(sections[kStoreFields].bytes)});
  const JsonValue meta = parseJson({base + sections[kMeta].offset, static_cast<size_t>(sections[kMeta].bytes)});
  const JsonValue* idField = meta.isObject() ? meta.find("idField") : nullptr;
  if (idField == nullptr || !idField->isString()) {
    fail("invalid metadata");
  }
  data->idField = idField->asString();
  if (data->fieldNames.size() != header.fieldCount) {
    fail("field count mismatch");
  }
  data->processTerm = static_cast<TermProcessor>(header.processTerm);
  data->slotCount = header.slotCount;
  if (header.nextId < header.slotCount) {
    fail("next id below the slot count");
  }
  data->nextId = header.nextId;
  data->documentCount = header.documentCount;
  data->dirtCount = header.dirtCount;

  const uint64_t slots = header.slotCount;
  const uint64_t terms = header.termCount;
  const uint64_t postings = header.postingCount;
  data->averageFieldLength =
      sectionSpan<double>(base, sections[kAverageFieldLength], header.fieldCount, "averageFieldLength");
  data->alive = sectionSpan<uint8_t>(base, sections[kAlive], slots, "alive");
  data->idOffsets = sectionSpan<uint64_t>(base, sections[kIdOffsets], slots + 1, "idOffsets");
  data->idBlob = sectionSpan<char>(base, sections[kIdBlob], sections[kIdBlob].bytes, "idBlob");
  data->storedOffsets = sectionSpan<uint64_t>(base, sections[kStoredOffsets], slots + 1, "storedOffsets");
  data->storedBlob = sectionSpan<char>(base, sections[kStoredBlob], sections[kStoredBlob].bytes, "storedBlob");
  data->fieldLengths =
      sectionSpan<uint32_t>(base, sections[kFieldLengths], slots * header.fieldCount, "fieldLengths");
  data->termOffsets = sectionSpan<uint64_t>(base, sections[kTermOffsets], terms + 1, "termOffsets");
  data->termBlob = sectionSpan<char>(base, sections[kTermBlob], sections[kTermBlob].bytes, "termBlob");
  data->postingOffsets = sectionSpan<uint64_t>(base, sections[kPostingOffsets], terms + 1, "postingOffsets");
  data->postingSlots = sectionSpan<uint32_t>(base, sections[kPostingSlots], postings, "postingSlots");
  data->postingFrequencies =
      sectionSpan<uint32_t>(base, sections[kPostingFrequencies], postings, "postingFrequencies");
  data->postingFields = sectionSpan<uint16_t>(base, sections[kPostingFields], postings, "postingFields");

  checkOffsets(data->idOffsets, data->idBlob.size, "idOffsets");
  checkOffsets(data->storedOffsets, data->storedBlob.size, "storedOffsets");
  checkOffsets(data->termOffsets, data->termBlob.size, "termOffsets");
  checkOffsets(data->postingOffsets, postings, "postingOffsets");
  uint32_t aliveCount = 0;
  for (const uint8_t isAlive : data->alive) {
    aliveCount += isAlive != 0 ? 1 : 0;
  }
  if (aliveCount != header.documentCount) {
    fail("document count mismatch");
  }
  for (size_t i = 0; i < postings; ++i) {
    if (data->postingSlots[i] >= header.slotCount || data->postingFields[i] >= header.fieldCount) {
      fail("posting out of range");
    }
  }

  data->storage = std::move(mapped);
  return data;
}

} // namespace minisearchturbo
