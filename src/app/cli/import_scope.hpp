#pragma once
#include "core/model.hpp"
#include "os/fs.hpp"
#include <filesystem>
#include <memory>
#include <string_view>

namespace voyemu::cli {
// One CLI invocation per process. Keep its source visible to helpers and its profile locked
// through consumption and cleanup. Standalone import callers keep their persistent cache.
class ImportIntermediates {
public:
    ImportIntermediates(const std::filesystem::path &root, std::string_view profile,
                        const std::filesystem::path &kit_originals = {});
    ~ImportIntermediates();
    ImportIntermediates(const ImportIntermediates &) = delete;
    ImportIntermediates &operator=(const ImportIntermediates &) = delete;

    static bool active(const std::filesystem::path &root, std::string_view profile);
    static std::unique_ptr<os::FileLock> writer(const std::filesystem::path &root,
                                                std::string_view profile);
    // Record the objects of an exclusive publication, never the difference of two cache scans.
    static bool publish(const std::filesystem::path &from, const std::filesystem::path &to);

    static bool publish_scatter(const std::filesystem::path &from, const std::filesystem::path &to);

private:
    struct Object {
        std::filesystem::path path;
        Json identity;
        bool directory;
        Json stamp(const std::filesystem::path &at) const;
    };
    static bool publish_owned(const std::filesystem::path &from, const std::filesystem::path &to,
                              bool scatter);
    void detach_scatter();
    std::vector<Object> scatter_;
    Json scatter_parent_;
    void prepare_parent(const std::filesystem::path &directory);
    void release() noexcept;
    std::filesystem::path directory_;
    std::unique_ptr<os::FileLock> lock_;
    bool kit_;
    std::string previous_;
    std::vector<Object> objects_;
};
} // namespace voyemu::cli
