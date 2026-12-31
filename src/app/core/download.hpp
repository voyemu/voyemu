#pragma once
#include "progress.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
namespace voyemu {
enum class DownloadEncoding {
    raw,
    base64
};

// The encoding of a pinned URL: gitiles serves a ?format=TEXT file as base64 of its pinned bytes;
// every other pin is served as it is.
inline DownloadEncoding pinned_url_encoding(std::string_view url) {
    return url.starts_with("https://android.googlesource.com/") && url.ends_with("?format=TEXT")
                   ? DownloadEncoding::base64
                   : DownloadEncoding::raw;
}

struct DownloadPin {
    std::string url, sha256;
    std::uint64_t maximum_bytes = 8ULL << 30;
    DownloadEncoding encoding = DownloadEncoding::raw;
    // What the console calls the download: a product name such as "Android Emulator 37.3.10", or
    // the catalog label of progress.name.<label> such as "qnx_host" with its version; neither means
    // the file name of the URL.
    std::string name, label, version;
    // The console shows nothing of this download; its caller reports the phase it belongs to.
    bool quiet = false;
};
void validate_download_pin(const DownloadPin &);
// The console name of a download: its name or the file name of its URL.
std::string download_name(const DownloadPin &);
// The progress arguments that name a download: name, and label and version when it has a label.
progress::Arguments download_names(const DownloadPin &);
// The DOWNLOAD_HTTP console error of a failed transfer that keeps the HTTP status of the final
// response, 0 when the host was not reached or the transfer stalled.
class DownloadHttpError : public cli::LocalizedError {
public:
    DownloadHttpError(std::string key, cli::MessageArguments arguments, long status)
        : cli::LocalizedError("DOWNLOAD_HTTP", std::move(key), std::move(arguments)),
          status_(status) {}

    [[nodiscard]] long status() const noexcept {
        return status_;
    }

private:
    long status_;
};
struct DownloadedBlob {
    std::filesystem::path file;
    std::uint64_t bytes{};
    bool cached = false;
};
using DownloadSink = std::function<void(std::string_view)>;
using DownloadTransport = std::function<void(const DownloadPin &, const DownloadSink &)>;
// Native HTTPS by default; the transport argument permits offline contract tests without sockets.
// A transport failure os::HttpsBusy (HTTP 429 or a server error from 500) is retried up to seven
// attempts in all. progress reports the download, its byte progress and a verified cached file.
DownloadedBlob download_pinned(const DownloadPin &, const std::filesystem::path &cache,
                               bool offline = false, std::uint64_t reserve_bytes = 20ULL << 30,
                               const DownloadTransport &transport = {});
// Raw assets whose verified download is itself the installation. The caller
// owns the destination lock and checks the component format before exclusive
// publication.
DownloadedBlob download_asset_file(const DownloadPin &, const std::filesystem::path &destination,
                                   const std::filesystem::path &stage, bool offline,
                                   std::uint64_t reserve, const DownloadTransport &transport,
                                   const std::function<void(const std::filesystem::path &)> &check,
                                   bool executable = false);
} // namespace voyemu
