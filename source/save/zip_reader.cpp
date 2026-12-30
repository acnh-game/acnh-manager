#include "save/zip_reader.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <sstream>
#include <vector>

#include <zlib.h>

namespace acnh_manager::save {
namespace {

constexpr std::uint32_t kLocalSig = 0x04034b50u;
constexpr std::uint32_t kCentralSig = 0x02014b50u;
constexpr std::uint32_t kEndSig = 0x06054b50u;
constexpr std::uint64_t kMaxCentralBytes = 2ull * 1024ull * 1024ull;

std::uint16_t U16(const unsigned char *p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t U32(const unsigned char *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

bool Fail(std::string *error, const char *message) {
    if (error != nullptr && error->empty()) *error = message;
    return false;
}

std::string Fold(std::string_view value) {
    std::string out(value);
    for (char &c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
    }
    return out;
}

}  // namespace

std::uint64_t ZipReader::ArchiveBytes() const {
    return m_source != nullptr ? m_source->Size() : 0;
}

bool ZipReader::Open(RandomReader *source, std::string *error) {
    m_source = nullptr;
    m_entries.clear();
    if (source == nullptr) return Fail(error, "archive source is missing");
    m_source = source;
    const std::uint64_t archive_size = source->Size();
    if (archive_size < 22) return Fail(error, "archive is too short");
    if (archive_size > kMaxArchiveBytes) {
        return Fail(error, "archive is larger than 100 MiB");
    }

    const std::size_t tail_size = static_cast<std::size_t>(
        std::min<std::uint64_t>(archive_size, 65557));
    std::vector<unsigned char> tail(tail_size);
    if (!source->ReadAt(archive_size - tail_size, tail.data(), tail.size())) {
        return Fail(error, "could not read archive directory");
    }
    std::size_t end_pos = tail.size();
    for (std::size_t i = tail.size() >= 22 ? tail.size() - 22 + 1 : 0;
         i-- > 0;) {
        if (U32(tail.data() + i) == kEndSig &&
            22u + U16(tail.data() + i + 20) == tail.size() - i) {
            end_pos = i;
            break;
        }
    }
    if (end_pos == tail.size()) return Fail(error, "ZIP end record is missing");
    const unsigned char *end = tail.data() + end_pos;
    if (U16(end + 4) != 0 || U16(end + 6) != 0) {
        return Fail(error, "multi-disk ZIP archives are not supported");
    }
    const std::uint16_t disk_entries = U16(end + 8);
    const std::uint16_t total_entries = U16(end + 10);
    if (disk_entries != total_entries || total_entries == 0 ||
        total_entries > kMaxArchiveEntries) {
        return Fail(error, "archive has an invalid member count");
    }
    if (disk_entries == 0xffffu || U32(end + 12) == 0xffffffffu ||
        U32(end + 16) == 0xffffffffu) {
        return Fail(error, "ZIP64 save archives are not supported");
    }
    const std::uint64_t central_size = U32(end + 12);
    const std::uint64_t central_offset = U32(end + 16);
    if (central_size == 0 || central_size > kMaxCentralBytes ||
        central_offset > archive_size ||
        central_size > archive_size - central_offset ||
        central_offset + central_size > archive_size - tail_size + end_pos) {
        return Fail(error, "archive directory is out of bounds");
    }

    std::vector<unsigned char> central(static_cast<std::size_t>(central_size));
    if (!source->ReadAt(central_offset, central.data(), central.size())) {
        return Fail(error, "could not read archive directory");
    }

    std::set<std::string> seen;
    std::uint64_t total_bytes = 0;
    std::size_t pos = 0;
    for (std::uint16_t index = 0; index < total_entries; ++index) {
        if (central.size() - pos < 46 || U32(central.data() + pos) != kCentralSig) {
            return Fail(error, "archive member header is invalid");
        }
        const unsigned char *p = central.data() + pos;
        const std::uint16_t flags = U16(p + 8);
        const std::uint16_t method = U16(p + 10);
        const std::uint32_t crc = U32(p + 16);
        const std::uint64_t compressed = U32(p + 20);
        const std::uint64_t uncompressed = U32(p + 24);
        const std::uint16_t name_size = U16(p + 28);
        const std::uint16_t extra_size = U16(p + 30);
        const std::uint16_t comment_size = U16(p + 32);
        const std::uint32_t local_offset = U32(p + 42);
        const std::size_t record_size =
            46ull + name_size + extra_size + comment_size;
        if (record_size > central.size() - pos) {
            return Fail(error, "archive member metadata is truncated");
        }
        if ((flags & 1u) != 0) return Fail(error, "encrypted ZIP members are not supported");
        if (method != 0 && method != 8) {
            return Fail(error, "archive member compression is not supported");
        }
        const std::string raw_name(reinterpret_cast<const char *>(p + 46), name_size);
        const bool directory = !raw_name.empty() && raw_name.back() == '/';
        std::string name;
        if (!NormalizeArchivePath(raw_name, directory, &name)) {
            return Fail(error, "archive contains an unsafe path");
        }
        if (compressed > kMaxArchiveBytes || uncompressed > kMaxArchiveBytes ||
            (!directory &&
             compressed > uncompressed + compressed / 8 + 4096)) {
            return Fail(error, "archive member has an invalid size");
        }
        if (!seen.insert(Fold(name)).second) {
            return Fail(error, "archive contains duplicate or case-colliding paths");
        }
        total_bytes += uncompressed;
        if (total_bytes > kMaxArchiveBytes) {
            return Fail(error, "archive expands beyond 100 MiB");
        }
        if (directory && (compressed != 0 || uncompressed != 0)) {
            return Fail(error, "archive directory has file contents");
        }

        std::array<unsigned char, 30> local{};
        if (local_offset > archive_size ||
            archive_size - local_offset < local.size() ||
            !source->ReadAt(local_offset, local.data(), local.size()) ||
            U32(local.data()) != kLocalSig) {
            return Fail(error, "archive member data is missing");
        }
        const std::uint64_t data_offset =
            static_cast<std::uint64_t>(local_offset) + 30u +
            U16(local.data() + 26) + U16(local.data() + 28);
        if (data_offset > archive_size ||
            compressed > archive_size - data_offset) {
            return Fail(error, "archive member data is out of bounds");
        }
        ZipEntry entry{};
        entry.path = name;
        entry.directory = directory;
        entry.method = method;
        entry.crc32 = crc;
        entry.compressed_size = compressed;
        entry.uncompressed_size = uncompressed;
        entry.data_offset = data_offset;
        m_entries.push_back(std::move(entry));
        pos += record_size;
    }
    if (pos != central.size()) return Fail(error, "archive directory has trailing bytes");
    return true;
}

bool ZipReader::ReadAll(const FileBegin &begin, const FileData &data,
                        std::string *error) {
    if (m_source == nullptr) return Fail(error, "archive is not open");
    std::vector<unsigned char> compressed;
    std::array<unsigned char, 32 * 1024> output{};
    for (const ZipEntry &entry : m_entries) {
        if (entry.directory) continue;
        if (!begin(entry)) return Fail(error, "archive reader stopped");
        compressed.resize(static_cast<std::size_t>(entry.compressed_size));
        if (!compressed.empty() &&
            !m_source->ReadAt(entry.data_offset, compressed.data(), compressed.size())) {
            return Fail(error, "could not read archive member");
        }

        std::uint64_t produced = 0;
        uLong crc = crc32(0L, Z_NULL, 0);
        if (entry.method == 0) {
            if (entry.compressed_size != entry.uncompressed_size) {
                return Fail(error, "stored archive member has mismatched sizes");
            }
            if (!compressed.empty()) {
                crc = crc32(crc, compressed.data(), static_cast<uInt>(compressed.size()));
                if (!data(compressed.data(), compressed.size())) {
                    return Fail(error, "archive reader stopped");
                }
            }
            produced = compressed.size();
        } else {
            z_stream stream{};
            if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
                return Fail(error, "could not start Deflate decoder");
            }
            stream.next_in = compressed.data();
            stream.avail_in = static_cast<uInt>(compressed.size());
            int status = Z_OK;
            while (status == Z_OK) {
                stream.next_out = output.data();
                stream.avail_out = static_cast<uInt>(output.size());
                status = inflate(&stream, Z_NO_FLUSH);
                const std::size_t got = output.size() - stream.avail_out;
                if (got != 0) {
                    if (produced + got > entry.uncompressed_size ||
                        !data(output.data(), got)) {
                        inflateEnd(&stream);
                        return Fail(error, "Deflate member exceeds its declared size");
                    }
                    crc = crc32(crc, output.data(), static_cast<uInt>(got));
                    produced += got;
                }
                if (status == Z_OK && stream.avail_in == 0 && got == 0) {
                    status = Z_DATA_ERROR;
                }
            }
            inflateEnd(&stream);
            if (status != Z_STREAM_END) return Fail(error, "Deflate member is corrupt");
        }
        if (produced != entry.uncompressed_size ||
            static_cast<std::uint32_t>(crc) != entry.crc32) {
            return Fail(error, "archive member failed its size or CRC check");
        }
    }
    return true;
}

}  // namespace acnh_manager::save
