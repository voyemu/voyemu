#pragma once
#include "check.hpp"
#include "interruption.hpp"
#include "logging.hpp"
#include "model.hpp"
#include "ordinary_path.hpp"
#include "process.hpp"

namespace voyemu {
// A crash may leave this sibling, but never a partial cache key. Adopt it only after the
// extractor has created it exclusively. No marker needs to be removed from the final inventory.
class ExtractionStage {
public:
    static std::filesystem::path sibling(const std::filesystem::path &destination) {
        return destination.parent_path() / (".extract-" + random_token());
    }

    ExtractionStage(const std::filesystem::path &path, Check need)
        : path_(path), need_(need), identity_(identity()) {}

    ExtractionStage(const ExtractionStage &) = delete;
    ExtractionStage &operator=(const ExtractionStage &) = delete;

    ~ExtractionStage() {
        try {
            if (!published_ && identity() == identity_) {
                std::filesystem::remove_all(path_);
            }
        } catch (...) {
            // Never retry removal when ownership is uncertain.
            logging::try_write(logging::Level::debug, "prepare", "cleanup.failed", "kind",
                               "extraction");
        }
    }

    void publish(const std::filesystem::path &destination, const char *name, const Json &receipt,
                 std::string_view pin = {}) {
        const auto file = path_ / name;
        auto pending = file;

        pending += ".pending";
        need_(identity() == identity_ &&
                      !std::filesystem::exists(std::filesystem::symlink_status(file)) &&
                      !std::filesystem::exists(std::filesystem::symlink_status(pending)),
              "fresh extraction receipt required");
        write_private_json(file, receipt);
        need_(read_private_json(file) == receipt && (pin.empty() || sha256_file(file) == pin),
              "extraction receipt differs");
        interruption::check();
        need_(identity() == identity_ && os::rename_exclusive(path_, destination),
              "exclusive extraction publication failed");
        published_ = true;
    }

private:
    os::FileObject identity() const {
        ordinary_path(path_, need_, PathForm::Normalized, "normalized extraction stage required",
                      "linked extraction stage", PathLinks::Reparse);
        const auto object = os::owned_file_object(path_, true).object;
        need_(object.has_value(), "owned extraction stage required");

        return object.value();
    }

    std::filesystem::path path_;
    Check need_;
    os::FileObject identity_;
    bool published_ = false;
};
} // namespace voyemu
