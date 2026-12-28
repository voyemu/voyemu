#include "runtime_fixture_wire.hpp"
#include "scratch_directory.hpp"
#include "session_internal.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

namespace voyemu {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Path = std::filesystem::path;

void require(bool ok, const std::string &why) {
    if (!ok) {
        throw std::runtime_error(why);
    }
}

bool listen_on(fixture_wire::Socket &socket, unsigned port) {
    sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    fixture_wire::nonblocking(socket.fd);

    return os::bind_socket(socket.fd, reinterpret_cast<sockaddr *>(&address), sizeof address) &&
           os::listen_socket(socket.fd, 8);
}

int sdk(const Path &root) {
    for (unsigned port = 5682; port >= 5554; port -= 2) {
        fixture_wire::Socket console(os::open_stream_socket(AF_INET));
        fixture_wire::Socket adbd(os::open_stream_socket(AF_INET));

        if (port == 5562 || !listen_on(console, port) || !listen_on(adbd, port + 1)) {
            continue;
        }

        write_private_json(root / "port", {{"port", port}});
        fixture_wire::Clients clients;
        auto mode = [&] {
            return read_private_json(root / "mode");
        };
        const auto end = Clock::now() + 25s;

        while (Clock::now() < end) {
            clients.accept(console.fd, [&](const fixture_wire::Peer &peer) {
                peer.write("Android Console: Authentication required\r\nOK\r\n");
                require(peer.line() == "auth synthetic", "unexpected console auth");
                peer.write("OK\r\n");

                if (peer.line() != "avd name") {
                    write_private_json(root / "mutation", {{"console", true}});
                }

                const auto value = mode();

                if (value.value("timeout", false)) {
                    peer.write("fix");
                    std::this_thread::sleep_for(1600ms);
                }

                if (value.contains("gate")) {
                    const auto gate = value.at("gate").get<std::string>();
                    write_private_json(root / (gate + "-held"), {{"held", true}});
                    const auto until = Clock::now() + 2s;

                    while (!std::filesystem::exists(root / (gate + "-release")) &&
                           Clock::now() < until) {
                        std::this_thread::sleep_for(1ms);
                    }
                }

                peer.write(value.value("console", std::string("fixture\nOK\n")));
            });

            if (std::filesystem::exists(root / "online")) {
                clients.accept(adbd.fd, [&](const fixture_wire::Peer &peer) {
                    fixture_wire::adb(
                            peer, [&](std::string_view command, bool shell) -> fixture_wire::Reply {
                                if (!shell ||
                                    command.find("qemu.voyemu.token") == std::string_view::npos) {
                                    write_private_json(root / "next",
                                                       {{"boot", command.find("boot_id") !=
                                                                         std::string_view::npos}});

                                    return {1, {}};
                                }

                                const auto value = mode();

                                return {value.value("exit", 0),
                                        value.at("token").get<std::string>()};
                            });
                });
            }

            std::this_thread::sleep_for(1ms);
        }

        return 1;
    }

    return 2;
}

struct Trace {
    std::ostringstream output;
    std::streambuf *previous = std::cerr.rdbuf(output.rdbuf());

    ~Trace() {
        std::cerr.rdbuf(previous);
    }

    int count(const std::string &message, const std::string &level) const {
        std::istringstream lines(output.str());
        std::string line;
        int result = 0;

        while (std::getline(lines, line)) {
            const auto entry = Json::parse(line);

            if (entry.at("message") == message && entry.at("level") == level) {
                ++result;
            }
        }

        return result;
    }
};
} // namespace

struct SessionRequestIoFixture {
    static void run(const Path &self, const Path &root, bool restore) {
        const auto id = random_token();
        const auto nonce = restore ? random_token() : id;
        Session s(root, id);
        const auto home = root / "emulator-home";
        ensure_private_directory(home);
        const auto auth = home / ".emulator_console_auth_token";
        require(os::create_private_file(auth), "console fixture");
        std::ofstream(auth) << "synthetic\n";
        const auto configure = [&](Json options) {
            if (!options.contains("token")) {
                options["token"] = nonce + "\n";
            }

            write_private_json(root / "mode", options);
        };
        configure(Json::object());
        ProcessSpec spec;
        spec.executable = self;
        spec.arguments = {"--sdk", root.string(), "qemu.voyemu.token=" + id};
        spec.output = root / "sdk.log";
        s.android_ = ChildProcess::launch_bound(spec);
        struct Cleanup {
            Session &s;

            ~Cleanup() {
                s.stop_owned_android_adb();
                s.android_.terminate(2000);
                s.android_spec_ = Json();
                s.android_identity_mismatch_ = false;
                s.stopped_ = true;
            }
        } cleanup{s};
        const auto deadline = Clock::now() + 5s;

        while (!std::filesystem::exists(root / "port")) {
            require(s.android_.alive() && Clock::now() < deadline, "SDK listeners");
            std::this_thread::sleep_for(5ms);
        }

        const auto port = read_private_json(root / "port").at("port").get<unsigned>();
        s.android_spec_ = {
                {"port", port},
                {"avd_name", "fixture"},
                {"executable", self.string()},
                {"owned_adb",
                 {{"schema", 1}, {"owner", id}, {"console_port", port}, {"adbd_port", port + 1}}}};
        s.android_generation_ = 1;
        s.android_powered_ = true;
        s.android_resume_ = restore;
        s.android_boot_nonce_ = nonce;
        auto &android = s.deliveries_["android"];
        android["quickboot"]["mode"] = restore ? "restore_requested" : "cold";
        s.record_android_processes(false);
        const auto receipt = root / "session-owner.json";
        const auto original = read_private_json(receipt);
        s.android_adb_console_port_ = port;
        s.android_adb_sink_ = std::make_unique<AndroidSdkAdbSink>();
        s.android_adb_ = std::make_shared<AndroidEmbeddedAdb>(port);
        s.android_adb_->attach([&] {
            std::unique_lock lock(s.mutex_, std::try_to_lock);

            return lock.owns_lock() && s.android_.alive() && s.android_.owns_tcp_listener(port) &&
                   s.android_.owns_tcp_listener(port + 1);
        });
        const auto poll = [&] {
            std::unique_lock lock(s.mutex_);
            const session_detail::Restore loan(s.android_io_state_lock_, &lock);
            s.next_android_ = {};
            s.advance_android(true, Clock::now());

            return android.at("stage_errors").at("guard").get<std::string>();
        };
        Trace trace;
        const auto errors = [&] {
            return trace.count("identity.unavailable", "error");
        };
        const auto waiting = [&] {
            return trace.count("identity.waiting", "info");
        };

        for (int i = 0; i < 51; ++i) {
            require(poll().starts_with("ANDROID_IDENTITY_NOT_READY:") && !s.android_identity_ &&
                            !s.android_seen_guest_ && !s.android_transport_attempted_ &&
                            !s.android_clock_observed_ &&
                            !android.contains("native_listener_ownership") &&
                            !std::filesystem::exists(root / "next") &&
                            !std::filesystem::exists(root / "mutation") &&
                            read_private_json(receipt) == original,
                    "offline poll crossed guard");
        }

        std::cout << "offline=51 waiting=" << waiting() << " errors=" << errors() << '\n';
        require(waiting() == 1 && errors() == 0, "initial offline classification");
        try {
            std::unique_lock lock(s.mutex_);
            s.assert_android_identity();
            throw std::runtime_error("strict call accepted offline transport");
        } catch (const VoyemuError &failure) {
            require(std::string_view(failure.what()).starts_with("ANDROID_IDENTITY_NOT_READY:") &&
                            errors() == 1,
                    "non-startup probe was relaxed");
        }

        {
            const session_detail::Restore closed(s.test_services_closed_, true);
            const session_detail::Restore restart(s.machine_restart_active_, true);
            require(poll().starts_with("ANDROID_ADB_OWNER:"), "closed guard permitted startup");
        }
        {
            const auto status = s.handle({{"op", "status"}});
            require(status.at("ok") && !status.at("stopped") && !s.android_identity_ &&
                            !status.at("deliveries")
                                     .at("android")
                                     .contains("native_listener_ownership"),
                    "status exposed premature proof");
            const session_detail::Restore budget(s.android_request_deadline_, Clock::now() - 1ms);
            require(poll().starts_with("ANDROID_IDENTITY_NOT_READY: identity deadline expired"),
                    "expired request budget");
            s.android_request_deadline_ = Clock::now() + 2s;
            const int before = errors();
            require(poll().starts_with("ANDROID_IDENTITY_NOT_READY:") && waiting() == 1 &&
                            errors() == before,
                    "bounded startup poll not recognized");
            const session_detail::Restore stopping(s.test_stop_requested_, true);
            require(poll().starts_with("ANDROID_ADB_OWNER:"), "stop accepted as startup");
        }
        const auto interrupt = [&](const std::string &gate, auto change) {
            configure({{"gate", gate}, {"token", s.android_boot_nonce_ + "\n"}});
            auto changed = std::async(std::launch::async, [&] {
                const auto end = Clock::now() + 3s;

                while (!std::filesystem::exists(root / (gate + "-held"))) {
                    require(Clock::now() < end, "console gate not reached");
                    std::this_thread::sleep_for(1ms);
                }

                std::lock_guard lock(s.mutex_);
                change();
                require(os::create_private_file(root / (gate + "-release")), "release gate");
            });
            auto result = poll();
            changed.get();

            return result;
        };
        android["stage_errors"]["guard"] = "new attach";
        require(interrupt("generation",
                          [&] {
                              ++s.android_generation_;
                          }) == "new attach" &&
                        !s.android_seen_guest_ && !s.android_identity_,
                "stale result published on replacement");
        --s.android_generation_;
        require(interrupt("closing",
                          [&] {
                              s.test_services_closed_ = true;
                          }).starts_with("ANDROID_ADB_OWNER:") &&
                        !s.android_identity_,
                "late observation accepted while closing");
        s.test_services_closed_ = false;
        configure(Json::object());
        auto foreign = original;
        foreign["android_processes"]["sdk_pid"] = 1;
        write_private_json(receipt, foreign);
        require(poll().starts_with("ANDROID_PROCESS_IDENTITY_UNKNOWN:") && !s.android_identity_,
                "foreign receipt while offline");
        write_private_json(receipt, original);
        auto unavailable = [&](const Json &options) {
            configure(options);
            const int before = errors();
            require(poll().starts_with("ANDROID_IDENTITY_NOT_READY:") && errors() == before + 1 &&
                            !s.android_identity_ && waiting() == 1,
                    "failure misclassified as pending or proven");
        };
        unavailable({{"timeout", true}});
        unavailable({{"console", "fixture\nextra\nOK\n"}});
        unavailable({{"console", "KO: rejected\n"}});
        configure({{"console", "different\nOK\n"}});
        require(poll().starts_with("ANDROID_IDENTITY_MISMATCH:") && s.android_identity_mismatch_ &&
                        !s.android_identity_,
                "offline token masked foreign AVD");
        unavailable(Json::object());
        require(os::create_private_file(root / "online"), "online gate");
        require(!s.android_adb_->run({"wait-for-device"}, 5000, 1024).exit_code,
                "online transport");
        unavailable({{"token", ""}});
        unavailable({{"token", "\n"}});
        unavailable({{"token", nonce}});
        unavailable({{"token", nonce + "\nextra\n"}});
        unavailable({{"exit", 1}, {"token", ""}});
        configure(Json::object());
        write_private_json(receipt, foreign);
        require(poll().starts_with("ANDROID_PROCESS_IDENTITY_UNKNOWN:") && !s.android_identity_ &&
                        !s.android_seen_guest_ &&
                        android.at("quickboot").at("mode") ==
                                (restore ? "restore_requested" : "cold"),
                "receipt rejection published proof");
        write_private_json(receipt, original);
        require(poll().starts_with("ANDROID_IDENTITY_NOT_READY: guest boot") &&
                        s.android_identity_ && s.android_seen_guest_ &&
                        trace.count("identity.proven", "info") == 1 &&
                        read_private_json(root / "next").at("boot") == true &&
                        android.at("quickboot").at("mode") == (restore ? "restored" : "cold"),
                "complete pair did not reach bootstrap");
        write_private_json(receipt, foreign);
        require(poll().starts_with("ANDROID_PROCESS_IDENTITY_UNKNOWN:") && !s.android_identity_ &&
                        s.android_seen_guest_,
                "foreign receipt retained admission");
        write_private_json(receipt, original);
        configure({{"token", nonce + "\r\n"}});
        require(poll().starts_with("ANDROID_IDENTITY_NOT_READY: guest boot") && s.android_identity_,
                "CRLF reproof after loss");
        unavailable({{"exit", 1}, {"token", ""}});
        configure({{"token", random_token() + "\n"}, {"console", "KO\n"}});
        require(poll().starts_with("ANDROID_IDENTITY_MISMATCH:") && s.android_identity_mismatch_ &&
                        !s.android_identity_ && s.android_seen_guest_,
                "mismatch masked by console failure");
        require(trace.output.str().find(nonce) == std::string::npos, "private output in probe log");
        try {
            s.stop();
            throw std::runtime_error("mismatched stop accepted");
        } catch (const VoyemuError &failure) {
            require(std::string_view(failure.what()).starts_with("ANDROID_IDENTITY_MISMATCH:") &&
                            !std::filesystem::exists(root / "mutation"),
                    "mismatch did not fence stop");
        }

        configure(Json::object());
        require(poll().starts_with("ANDROID_IDENTITY_NOT_READY: guest boot") &&
                        s.android_identity_ && !s.android_identity_mismatch_,
                "fresh proof did not restore admission");

        if (restore) {
            configure({{"token", id + "\n"}});
            require(poll().starts_with("ANDROID_IDENTITY_NOT_READY: guest boot") &&
                            !s.android_resume_ && s.android_boot_nonce_ == id &&
                            android.at("quickboot").at("mode") == "sdk_cold_fallback",
                    "real cold fallback not committed");
        }

        require(interrupt("lease",
                          [&] {
                              s.android_adb_->detach();
                          }).starts_with("ANDROID_ADB_OWNER:") &&
                        !s.android_identity_ && s.android_seen_guest_,
                "detached lease published proof");
        unavailable(Json::object());
        require(trace.count("identity.proven", "info") == 1, "repeated proof event");
    }
};
} // namespace voyemu

int main(int argc, char **argv) {
    try {
        if (auto result = voyemu::ChildProcess::run_child_owner(argc, argv)) {
            return *result;
        }

        if (argc == 4 && std::string_view(argv[1]) == "--sdk") {
            return voyemu::sdk(argv[2]);
        }

        if (argc != 2 ||
            (std::string_view(argv[1]) != "cold" && std::string_view(argv[1]) != "restore")) {
            return 2;
        }

        const voyemu::ScratchDirectory root("posix-identity");
        voyemu::SessionRequestIoFixture::run(std::filesystem::canonical(argv[0]), root.path(),
                                             std::string_view(argv[1]) == "restore");
        std::cout << "posix identity passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}
