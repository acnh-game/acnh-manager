#pragma once

/* Small, bounded ZIP reader for save archives.  Stored and Deflate entries
   are supported, which covers both the mini program (stored) and the Python
   agent exporter (Deflate).  The reader validates every member before
   Manager is allowed to open the target save for writing. */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "save/archive_rules.hpp"

namespace acnh_manager::save {

class RandomReader {
public:
    virtual ~RandomReader() = default;
    virtual std::uint64_t Size() const = 0;
    virtual bool ReadAt(std::uint64_t offset, void *out,
                        std::size_t size) = 0;
};

struct ZipEntry {
    std::string path;
    bool directory{false};
    std::uint16_t method{0};
    std::uint32_t crc32{0};
    std::uint64_t compressed_size{0};
    std::uint64_t uncompressed_size{0};
    std::uint64_t data_offset{0};
};

class ZipReader {
public:
    bool Open(RandomReader *source, std::string *error);

    const std::vector<ZipEntry> &Entries() const { return m_entries; }
    std::uint64_t ArchiveBytes() const;

    /* Decompress all regular files and verify method, size and CRC.  The
       callback receives the normalized path and unbroken chunks of that
       member in archive order.  Returning false aborts. */
    using FileBegin = std::function<bool(const ZipEntry &)>;
    using FileData = std::function<bool(const void *, std::size_t)>;
    bool ReadAll(const FileBegin &begin, const FileData &data,
                 std::string *error);

private:
    RandomReader *m_source{nullptr};
    std::vector<ZipEntry> m_entries;
};

}  // namespace acnh_manager::save
