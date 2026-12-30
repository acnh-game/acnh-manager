#pragma once

#include <string>

namespace acnh_manager::net {

struct SaveUploadPageLabels {
    std::string title;
    std::string hint;
    std::string choose_title;
    std::string choose_hint;
    std::string selected;
    std::string choose_file;
    std::string upload;
    std::string uploading;
    std::string complete;
    std::string complete_hint;
    std::string error;
};

std::string BuildSaveUploadPage(const SaveUploadPageLabels &labels);

}  // namespace acnh_manager::net
