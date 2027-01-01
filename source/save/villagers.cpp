#include "save/villagers.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace acnh_manager::save::villagers {
namespace {

constexpr std::size_t kMemory0 = 4;
constexpr std::size_t kMemorySize = 0x5F0;
constexpr std::size_t kTownIdentitySize = 24;
constexpr std::size_t kMoveType = 0x1267A;
constexpr std::size_t kEventFlags = 0x1267C;
constexpr std::size_t kFlagAbandonedHouse = 0x09;
constexpr std::size_t kFlagMoveInCompletion = 0x05;
constexpr std::size_t kFlagForceMoveOut = 0x18;

std::size_t AnimalOffset(std::size_t slot) {
    return kAnimalBase + slot * kAnimalSize;
}

std::size_t HouseOffset(std::size_t slot) {
    return kHouseBase + slot * kHouseSize;
}

std::uint16_t EventCount(const std::vector<std::uint8_t> &bytes,
                         std::size_t animal, std::size_t index) {
    const std::size_t at = animal + kEventFlags + index * 2;
    return static_cast<std::uint16_t>(bytes[at]) |
           static_cast<std::uint16_t>(bytes[at + 1] << 8);
}

bool IsNormalResident(const std::vector<std::uint8_t> &bytes, std::size_t slot,
                      const std::map<std::uint8_t, std::size_t> &houses,
                      Resident *resident, std::string *error) {
    if (bytes.size() != kMainSize) {
        if (error != nullptr) *error = "main.dat size is not revision 34";
        return false;
    }
    const std::size_t animal = AnimalOffset(slot);
    if (animal + kAnimalSize > bytes.size()) {
        if (error != nullptr) *error = "animal slot is outside main.dat";
        return false;
    }

    const std::uint8_t species = bytes[animal];
    const std::uint8_t variant = bytes[animal + 1];
    const std::uint8_t personality = bytes[animal + 2];
    if (species > 0x7F || variant >= 100 || personality > 7) {
        if (error != nullptr) *error = "resident identity is not a known animal";
        return false;
    }

    const auto house = houses.find(static_cast<std::uint8_t>(slot));
    if (house == houses.end()) {
        if (error != nullptr) *error = "resident has no uniquely linked house";
        return false;
    }
    if (EventCount(bytes, animal, kFlagMoveInCompletion) != 1 ||
        EventCount(bytes, animal, kFlagForceMoveOut) != 0 ||
        EventCount(bytes, animal, kFlagAbandonedHouse) != 0 ||
        (bytes[animal + kMoveType] & 2) != 0) {
        if (error != nullptr) *error = "resident is in a transitional lifecycle";
        return false;
    }

    if (resident != nullptr) {
        resident->slot = static_cast<std::uint8_t>(slot);
        resident->species = species;
        resident->variant = variant;
        resident->personality = personality;
        // Filled by the caller, which can match the species byte against known ids.
    }
    return true;
}

/*
 * The templates carry the canonical spelling (for example brd03), while the encoded
 * record carries species/variant numeric enums.  Build a lookup from the first three
 * bytes of each template instead of maintaining another game enum here.
 */
std::string TemplateIdForRecord(const std::uint8_t *key,
                                const TemplateTable &templates) {
    for (const auto &[id, pair] : templates) {
        if (pair.animal != nullptr && std::memcmp(pair.animal, key, 2) == 0)
            return id;
    }
    return {};
}

Result Invalid(std::string error) {
    Result result{};
    result.error = std::move(error);
    return result;
}

}  // namespace

Result ListResidents(const std::vector<std::uint8_t> &decrypted_main,
                     const TemplateTable &templates) {
    Result result{};
    if (decrypted_main.size() != kMainSize)
        return Invalid("main.dat size is not revision 34");

    std::map<std::uint8_t, std::size_t> house_for_slot;
    for (std::size_t house = 0; house < kCapacity; ++house) {
        const std::size_t at = HouseOffset(house) + kHouseNpc1;
        if (at >= decrypted_main.size()) return Invalid("house table is truncated");
        const auto npc1 = decrypted_main[at];
        if (npc1 >= kCapacity) continue;
        if (house_for_slot.find(npc1) != house_for_slot.end())
            return Invalid("two houses point at the same resident slot");
        house_for_slot.emplace(npc1, house);
    }

    for (std::size_t slot = 0; slot < kCapacity; ++slot) {
        const std::uint8_t *identity = decrypted_main.data() + AnimalOffset(slot);
        const std::string id = TemplateIdForRecord(identity, templates);
        Resident resident{};
        std::string reason;
        if (IsNormalResident(decrypted_main, slot, house_for_slot, &resident,
                             &reason) && !id.empty()) {
            resident.internal_id = id;
            result.residents.push_back(std::move(resident));
            continue;
        }
        /* Only the game's unfilled placeholder is advertised as vacant:
           unknown animal identity, no linked house, and the placeholder
           personality sentinel.  A known identity in a transitional
           lifecycle is deliberately neither editable nor "empty". */
        if (id.empty() && house_for_slot.find(static_cast<std::uint8_t>(slot)) ==
                              house_for_slot.end() &&
            identity[2] > 7) {
            result.empty_slots.push_back(static_cast<std::uint8_t>(slot));
        }
    }
    result.ok = true;
    return result;
}

Result ReplaceBatch(const std::vector<std::uint8_t> &decrypted_main,
                    const TemplateTable &templates,
                    const std::vector<Replacement> &replacements) {
    if (replacements.empty()) return Invalid("replacement batch is empty");
    if (replacements.size() > kCapacity) return Invalid("replacement batch is too large");

    Result listed = ListResidents(decrypted_main, templates);
    if (!listed.ok) return listed;
    std::map<std::uint8_t, Resident> resident_by_slot;
    for (const Resident &resident : listed.residents)
        resident_by_slot.emplace(resident.slot, resident);

    std::set<std::uint8_t> source_slots;
    std::map<std::uint8_t, std::string> final_ids;
    std::map<std::uint8_t, std::size_t> house_for_slot;
    for (std::size_t house = 0; house < kCapacity; ++house) {
        const auto npc1 = decrypted_main[HouseOffset(house) + kHouseNpc1];
        if (npc1 >= kCapacity) continue;
        if (!house_for_slot.emplace(npc1, house).second)
            return Invalid("two houses point at the same resident slot");
    }
    for (const Resident &resident : listed.residents)
        final_ids.emplace(resident.slot, resident.internal_id);

    for (const Replacement &replacement : replacements) {
        if (replacement.slot >= kCapacity) return Invalid("resident slot is out of range");
        if (!source_slots.insert(replacement.slot).second)
            return Invalid("resident slot appears more than once in the batch");
        const auto resident = resident_by_slot.find(replacement.slot);
        if (resident == resident_by_slot.end())
            return Invalid("resident slot is empty or not safe to replace");
        if (resident->second.internal_id != replacement.expected_internal_id)
            return Invalid("resident identity does not match the current save");
        const auto target = templates.find(replacement.target_internal_id);
        if (target == templates.end() || target->second.animal == nullptr ||
            target->second.house == nullptr) {
            return Invalid("target animal has no complete revision 34 template");
        }
        final_ids[replacement.slot] = replacement.target_internal_id;
    }

    std::set<std::string> ids;
    for (const auto &[slot, id] : final_ids) {
        (void)slot;
        if (!ids.insert(id).second)
            return Invalid("final resident list would contain a duplicate animal");
    }

    Result result{};
    result.bytes = decrypted_main;
    for (const Replacement &replacement : replacements) {
        const Resident &resident = resident_by_slot.at(replacement.slot);
        const TemplatePair &target = templates.at(replacement.target_internal_id);
        const std::size_t animal = AnimalOffset(replacement.slot);
        const std::size_t house = HouseOffset(house_for_slot.at(resident.slot));

        std::array<std::uint8_t, kAnimalSize> next_animal{};
        std::array<std::uint8_t, kHouseSize> next_house{};
        std::memcpy(next_animal.data(), target.animal, next_animal.size());
        std::memcpy(next_house.data(), target.house, next_house.size());

        // NHSE VillagerSwap.AdaptVillager: carry the old first player memory over,
        // but pair it with the new template's island identity.
        const std::uint8_t *old_memory = decrypted_main.data() + animal + kMemory0;
        const std::uint8_t *new_memory = target.animal + kMemory0;
        std::memcpy(next_animal.data() + kMemory0, old_memory, kMemorySize);
        std::memcpy(next_animal.data() + kMemory0, new_memory, kTownIdentitySize);

        // Keep the destination-specific house links from the old slot/state.
        const std::uint8_t *old_house = decrypted_main.data() + house;
        next_house[kHouseNpc1] = old_house[kHouseNpc1];
        next_house[kHouseNpc2] = old_house[kHouseNpc2];
        next_house[kHouseBuildPlayer] = old_house[kHouseBuildPlayer];

        std::memcpy(result.bytes.data() + animal, next_animal.data(), next_animal.size());
        std::memcpy(result.bytes.data() + house, next_house.data(), next_house.size());
    }

    result.residents = std::move(listed.residents);
    result.ok = true;
    return result;
}

}  // namespace acnh_manager::save::villagers
