#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace acnh_manager::save::villagers {

inline constexpr std::size_t kMainSize = 0x9B0E90;
inline constexpr std::size_t kCapacity = 10;
inline constexpr std::size_t kAnimalBase = 0x120;
inline constexpr std::size_t kAnimalSize = 0x13230;
inline constexpr std::size_t kHouseBase = 0x481D20;
inline constexpr std::size_t kHouseSize = 0x12E8;
inline constexpr std::size_t kHouseNpc1 = 0x1C4;
inline constexpr std::size_t kHouseNpc2 = 0x1C5;
inline constexpr std::size_t kHouseBuildPlayer = 0x1D0;

struct TemplatePair {
    const std::uint8_t *animal{nullptr};
    const std::uint8_t *house{nullptr};
};

using TemplateTable = std::map<std::string, TemplatePair>;

struct Resident {
    std::uint8_t slot{};
    std::uint8_t species{};
    std::uint8_t variant{};
    std::uint8_t personality{};
    std::string internal_id;
};

struct Replacement {
    std::uint8_t slot{};
    std::string expected_internal_id;
    std::string target_internal_id;
};

struct Result {
    bool ok{false};
    std::string error;
    std::vector<Resident> residents;
    std::vector<std::uint8_t> empty_slots;
    std::vector<std::uint8_t> bytes;
};

/*
 * Return addressable, normal in-residence animals only.  A fixed ten-record array is
 * not an occupancy list.  NHSE does not provide an occupancy oracle, so the rule is
 * intentionally conservative and is shared by listing and planning:
 *   - species/variant forms a known animal id and personality is in 0..7;
 *   - exactly one house has NPC1 == slot;
 *   - MoveInCompletion is complete, ForceMoveOut/AbandonedHouse are clear, and the
 *     serialized MovingOut bit is clear.
 * Transitional records remain untouched and are not exposed for replacement.
 */
Result ListResidents(const std::vector<std::uint8_t> &decrypted_main,
                     const TemplateTable &templates);

Result ReplaceBatch(const std::vector<std::uint8_t> &decrypted_main,
                    const TemplateTable &templates,
                    const std::vector<Replacement> &replacements);

}  // namespace acnh_manager::save::villagers
