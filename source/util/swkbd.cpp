#include "util/swkbd.hpp"

#include <switch.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace acnh_manager::util {
namespace {

std::string Describe(const char *what, Result rc) {
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "%s failed (0x%08x)", what, static_cast<unsigned>(rc));
    return buffer;
}

/* Long enough for any address a phone browser would hand out, and a fixed buffer because that is
   what the service writes into. */
constexpr std::size_t kMaxLine = 1024;

}  // namespace

bool AskForLine(const std::string &initial, const std::string &hint, std::string *out,
                std::string *error, std::size_t max_utf16_units,
                bool allow_empty, bool multilingual) {
    out->clear();
    if (max_utf16_units > kMaxLine) max_utf16_units = kMaxLine;
    SwkbdConfig kbd{};
    Result rc = swkbdCreate(&kbd, 0);
    if (R_FAILED(rc)) {
        *error = Describe("opening the software keyboard", rc);
        return false;
    }
    swkbdConfigMakePresetDefault(&kbd);
    if (multilingual) {
        /* PresetDefault is fixed to QWERTY. Normal alone still tends to open
           the Latin keyboard first, so CJK system languages must select their
           explicit SwkbdType to expose the console's input method. */
        SwkbdType type = SwkbdType_Normal;
        if (R_SUCCEEDED(setInitialize())) {
            std::uint64_t code = 0;
            SetLanguage language = SetLanguage_ENUS;
            if (R_SUCCEEDED(setGetSystemLanguage(&code)) &&
                R_SUCCEEDED(setMakeLanguage(code, &language))) {
                switch (language) {
                    case SetLanguage_ZHCN:
                    case SetLanguage_ZHHANS:
                        type = SwkbdType_ZhHans;
                        break;
                    case SetLanguage_ZHTW:
                    case SetLanguage_ZHHANT:
                        type = SwkbdType_ZhHant;
                        break;
                    case SetLanguage_KO:
                        type = SwkbdType_Korean;
                        break;
                    default:
                        break;
                }
            }
            setExit();
        }
        swkbdConfigSetType(&kbd, type);
    }
    swkbdConfigSetStringLenMax(&kbd,
        static_cast<s32>(std::max<std::size_t>(1, max_utf16_units)));
    if (!initial.empty()) {
        swkbdConfigSetInitialText(&kbd, initial.c_str());
    }
    if (!hint.empty()) {
        swkbdConfigSetGuideText(&kbd, hint.c_str());
    }
    char line[kMaxLine] = {};
    rc = swkbdShow(&kbd, line, sizeof(line));
    swkbdClose(&kbd);
    if (R_FAILED(rc)) {
        /* A cancelled keyboard comes back as an error too, and that is not a failure the player
           needs to hear about: the caller decides, and the log keeps the code. */
        *error = Describe("the software keyboard was dismissed", rc);
        return false;
    }
    *out = line;
    if (out->empty() && !allow_empty) {
        *error = "the address was left empty";
        return false;
    }
    return true;
}

}  // namespace acnh_manager::util
