#include "ivicast_log.hpp"
#include "os/fs.hpp"
#include "session_internal.hpp"

namespace voyemu {
std::string_view navigation_pull_result_state(std::string_view reason, bool revoked) {
    if (reason.empty()) {
        return "published";
    }

    return revoked ? "binding_lost" : reason;
}

void navigation_pull_result(CastTrace &trace, std::uint64_t request, std::string_view reason,
                            bool revoked) {
    trace.change(trace.result, request, navigation_pull_result_state(reason, revoked));
}

namespace {
constexpr int navigation_pull_timeout_ms = 2000;
} // namespace

void Session::attach_navigation_admission() {
    // Never reload an earlier admission, even when a session directory is reused.
    const auto path = directory_ / ("navigation-" + std::to_string(cluster_generation_) + "-" +
                                    random_token() + ".bin");

    navigation_admission_ = std::make_unique<NavigationAdmissionStorage>(path, session_id_,
                                                                         cluster_generation_);

    navigation_admission_->trace.sink = cast_debug_sink();

    if (interguest_link_) {
        interguest_link_->watch_navigation(
                [weak = std::weak_ptr(navigation_admission_->live)](auto evidence) {
                    if (auto target = weak.lock()) {
                        target->observe(evidence);
                    }
                });
    }

    next_navigation_pull_ = {};
}

void Session::remove_navigation_backing() {
    if (navigation_admission_) {
        try {
            if (interguest_link_) {
                interguest_link_->watch_navigation({});
            }

            navigation_admission_->live->close();
        } catch (const std::exception &error) {
            logging::try_write(logging::Level::error, "navigation", "producer.revoke_failed",
                               "error", error.what());
        }

        navigation_admission_.reset();
    }
}

void Session::pull_navigation() {
    const auto now = media::ReadClock::now();

    if (!navigation_admission_ || now < next_navigation_pull_) {
        return;
    }

    auto &feed = *navigation_admission_->live;
    const auto cast = feed.pull_snapshot(navigation_admission_->trace);

    // No ADB polling or artificial two-second gap when the exchange is idle.
    if (!cast.request) {
        return;
    }

    const auto generation = android_generation_;
    next_navigation_pull_ = now + std::chrono::milliseconds(20);
    Json phases = Json::array();
    auto mark = [&](std::string_view stage, auto from) {
        phases.push_back({{"phase", stage},
                          {"us", std::chrono::duration_cast<std::chrono::microseconds>(
                                         media::ReadClock::now() - from)
                                         .count()}});
    };

    if (android_spec_.empty() || !android_powered_ || !android_identity_ || !qnx_.alive() ||
        generation == navigation_admission_->unsupported_android_generation) {
        navigation_pull_result(navigation_admission_->trace, cast.request, "android_not_ready",
                               false);
        feed.revoke();

        return;
    }

    std::string phase = "observation";
    auto reject = [&](std::string reason) {
        const bool revoked = feed.revoke();

        navigation_pull_result(navigation_admission_->trace, cast.request, reason, revoked);

        if (reason != "revoked.inactive" || revoked) {
            logging::try_write(
                    logging::Level::info, "navigation", "producer.rejected",
                    {{"reason", reason},
                     {"revoked", revoked},
                     {"phases", phases},
                     {"elapsed_ms", std::chrono::duration_cast<std::chrono::milliseconds>(
                                            media::ReadClock::now() - now)
                                            .count()}});
        }
    };
    try {
        const auto epoch = navigation_epoch();
        const auto port = android_spec_.at("port").get<unsigned>();
        auto owned = [&] {
            return generation == android_generation_ && android_.owns_tcp_listener(port) &&
                   android_.owns_tcp_listener(port + 1) && qnx_.alive();
        };
        auto screen = [&]() -> std::optional<std::size_t> {
            const auto path = directory_ / "frame-owner.json";

            if (!std::filesystem::exists(path)) {
                return {};
            }

            const auto claim = read_private_json(path, 2048);

            if (claim.value("schema", 0) != 1 || !claim.value("screen_stream", false) ||
                claim.value("source", std::string{}) != "original-OEM-Screen-BMP") {
                return {};
            }

            const auto address = claim.at("producer_address").get<std::uint64_t>();

            for (std::size_t i = 0; i < producers_.size(); ++i) {
                const auto &owner = graphics_owners_.at(i);

                if (producers_[i] == address && owner.pid && owner.incarnation && owner.nonce &&
                    graphics_.at(i).alive()) {
                    return i;
                }
            }

            return {};
        };
        const auto index = screen();

        if (!index || !owned()) {
            navigation_pull_result(navigation_admission_->trace, cast.request, "no_owner", false);
            feed.revoke();

            return;
        }

        const auto &owner = graphics_owners_.at(*index);
        const auto transport = owned_android_adb(android_spec_, android_.pid(), generation);
        const auto lease = transport->lease();
        const CanGuestIdentity identity{session_id_,
                                        android_spec_.at("avd_name").get<std::string>(),
                                        android_boot_nonce_, android_resume_};
        AdmissionMeasurements measure;
        measure.screen = {session_id_,
                          epoch.at("cluster_incarnation").get<std::string>(),
                          std::to_string(owner.nonce),
                          cluster_generation_,
                          owner.pid,
                          owner.incarnation};
        mark("identity", now);
        const auto previous = feed.binding();
        const auto reason = navigation_cycle(
                feed, measure, cast, *transport, lease, identity, navigation_pull_timeout_ms, epoch,
                [this] {
                    return navigation_epoch();
                },
                [&] {
                    return owned() && index == screen();
                },
                [&](const auto &args, int left) {
                    return adb(args, left);
                },
                mark, phase);

        if (!reason.empty()) {
            return reject(reason);
        }

        navigation_pull_result(navigation_admission_->trace, cast.request, {}, false);

        if (const auto active = feed.binding()) {
            if (previous != active) {
                const auto &binding = *active;
                logging::try_write(logging::Level::info, "navigation", "admission.measured",
                                   {{"generation", cluster_generation_},
                                    {"show", binding.key.show},
                                    {"view", admission_view(binding.key.view)},
                                    {"width", binding.geometry.width},
                                    {"height", binding.geometry.height},
                                    {"publication", binding.receipt.publication},
                                    {"phases", phases},
                                    {"ivc_connection", cast.connection},
                                    {"request", cast.request},
                                    {"hmig_generation", cast.generation},
                                    {"hmig_event", cast.event >> 3}});
            }
        }
    } catch (const std::exception &error) {
        const bool revoked = feed.revoke();

        navigation_pull_result(navigation_admission_->trace, cast.request, "failed", revoked);

        if (message_code(error.what()) == "IPK_NAVIGATION_UNSUPPORTED") {
            navigation_admission_->unsupported_android_generation = generation;
        }

        const auto code = message_code(error.what());

        if (code == "NAVIGATION_EXPIRED") {
            phase = "freshness";
        }

        logging::try_write(logging::Level::info, "navigation", "producer.step_failed",
                           {{"phase", code == "CAN_STALE" ? "revoked" : phase},
                            {"code", code},
                            {"phases", phases},
                            {"elapsed_ms", std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   media::ReadClock::now() - now)
                                                   .count()}});
    }
}
} // namespace voyemu
