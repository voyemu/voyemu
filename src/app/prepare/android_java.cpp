#include "android_java.hpp"
#include "pinned_asset.hpp"
namespace voyemu {
std::filesystem::path install_android_java(const std::filesystem::path &root, const Json &pin,
                                           bool offline, std::uint64_t reserve,
                                           const DownloadTransport &transport) {
    const auto sha = pin.at("sha256").get<std::string>();
    const auto archive = install_android_asset(root,
                                               {pin.at("url").get<std::string>(),
                                                sha,
                                                256ULL << 20,
                                                DownloadEncoding::raw,
                                                {},
                                                "guest_java"},
                                               offline, reserve, transport);

    record_local_asset_use(root, sha);

    return archive;
}
} // namespace voyemu
