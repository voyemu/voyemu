#include "file_patch.hpp"
#include "init_patch.hpp"
#include "model.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <thread>
using namespace voyemu;

constexpr ProfileScope qinggan09_scope{ProfilePlatform::qinggan09, ProfileBoard::sa8155},
        nxp_scope{ProfilePlatform::qinggan09, ProfileBoard::nxp},
        qinggan11_scope{ProfilePlatform::qinggan11, ProfileBoard::sa8155},
        passion_scope{ProfilePlatform::passion, ProfileBoard::sa8155};

static void check(bool ok, const char *text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}

int main(int argc, char **argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--codec-input") {
            const auto source = std::filesystem::canonical(argv[2]);
            const std::string
                    before = "2262964922a876a51c3b5186f094afb136ce9daae0678f9820f11e86e058e353",
                    after = "11d1e2cb76995985aa319e08fca8a6286bc7c701ecb71ed5a7822b4816bce86f";
            check(sha256_file(source) == before && std::filesystem::file_size(source) == 632488,
                  "exact extracted A9 codec input required");
            PinnedFilePatch node{"ccodec-allocation-a9", 28, source, before, after};
            node.profile = "test-qinggan09";
            node.scope = qinggan09_scope;
            const auto output = prepare_file_patches(std::vector<PinnedFilePatch>{node});
            check(output.size() == 1 && sha256_bytes(output[0]) == after,
                  "native codec node must dispatch exact guarded transform");
            std::ifstream input(source, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(input)), {});

            for (std::size_t i = 0; i < bytes.size(); ++i) {
                if ((i < 0x1bcf0 || i >= 0x1bcf8) && (i < 0x1646c || i >= 0x16470) &&
                    (i < 0x16474 || i >= 0x16478)) {
                    check(bytes[i] == output[0][i],
                          "codec node changed bytes outside guarded extent");
                }
            }

            for (unsigned which = 0; which < 5; ++which) {
                auto invalid = node;

                if (which == 0) {
                    invalid.api = 30;
                }

                if (which == 1) {
                    invalid.scope = passion_scope;
                }

                if (which == 2) {
                    invalid.scope.reset();
                }

                if (which == 3) {
                    invalid.output_sha256 = before;
                }

                if (which == 4) {
                    invalid.input_sha256 = after;
                }

                bool refused = false;
                try {
                    prepare_file_patches(std::vector<PinnedFilePatch>{invalid});
                } catch (...) {
                    refused = true;
                }

                check(refused, "codec profile/API/pin boundary weakened");
            }

            const auto draft = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                               ("voyemu-codec-file-node-" + random_token());
            struct Cleanup {
                std::filesystem::path p;

                ~Cleanup() {
                    std::error_code e;
                    std::filesystem::remove_all(p, e);
                }
            } cleanup{draft};
            publish_file_patches(std::vector<PinnedFilePatch>{node}, draft);
            const auto receipt = read_private_json(draft / "receipt.json");
            check(receipt.at("files")[0].at("profile") == node.profile &&
                          sha256_file(draft / "ccodec-allocation-a9.output") == after &&
                          sha256_file(source) == before,
                  "codec publication lost source/profile/output provenance");
            std::cout
                    << "pinned codec native node, publication, guarded extents and five strict negatives passed\n";

            return 0;
        }

        if (argc == 3 && std::string_view(argv[1]) == "--qinggan11-731-public-library") {
            const auto source = std::filesystem::canonical(argv[2]);
            const std::string
                    pin = "34c43bf7099fc57daf2db5de07891eb20f76eafa6d9d8a4f4f01e0cefb48c070",
                    after_pin = "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763";
            check(sha256_file(source) == pin,
                  "exact native-extracted API30 platform public list required");
            std::ifstream input(source, std::ios::binary);
            const std::string baseline((std::istreambuf_iterator<char>(input)), {});
            PinnedFilePatch node{"public-qg-runtime-api30", 30, source, pin, after_pin};
            node.scope = qinggan11_scope;
            const auto output = prepare_file_patches(std::vector<PinnedFilePatch>{node});
            check(output.size() == 1 && baseline.size() == 471 && output[0].size() == 491 &&
                          output[0].substr(0, baseline.size()) == baseline &&
                          output[0].substr(baseline.size()) == "libqg_runtime.so 64\n",
                  "all existing platform bytes preserved with one own 64-bit library");
            const auto scratch =
                    std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                    ("qinggan11-731-public-library-" + random_token());
            ensure_private_directory(scratch);
            struct Cleanup {
                std::filesystem::path p;

                ~Cleanup() {
                    std::error_code error;
                    std::filesystem::remove_all(p, error);
                }
            } cleanup{scratch};

            for (unsigned mode = 0; mode < 9; ++mode) {
                auto bad = node;
                std::vector<PinnedFilePatch> nodes;

                if (mode == 0) {
                    bad.api = 28;
                }

                if (mode == 1) {
                    bad.scope = nxp_scope;
                }

                if (mode == 2) {
                    bad.scope.reset();
                }

                if (mode == 3) {
                    bad.input_sha256 = std::string(64, '0');
                }

                if (mode == 4) {
                    bad.output_sha256 = std::string(64, '0');
                }

                if (mode >= 5 && mode <= 7) {
                    const std::string bytes =
                            mode == 5   ? output[0]
                            : mode == 6 ? baseline + "libunrelated_private.so 64\n"
                                        : baseline + "libqg_runtime.so 64\nlibqg_runtime.so 64\n";
                    bad.input = scratch / ("input-" + std::to_string(mode));
                    std::ofstream file(bad.input, std::ios::binary);
                    file << bytes;
                    file.close();
                    bad.input_sha256 = sha256_bytes(bytes);
                }

                nodes.push_back(bad);

                if (mode == 8) {
                    nodes.push_back(bad);
                }

                bool denied = false;
                try {
                    prepare_file_patches(nodes);
                } catch (const std::exception &) {
                    denied = true;
                }

                check(denied, "unsupported public library graph accepted");
            }

            check(sha256_file(source) == pin, "platform list input unchanged");
            std::cout
                    << "actual platform public list bytes/own64 entry and nine negatives passed\n";

            return 0;
        }

        check(argc == 1, "unknown test argument");
        const auto directory = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                               ("voyemu-init-pins-" + random_token());
        ensure_private_directory(directory);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::error_code error;
                std::filesystem::remove_all(path, error);
            }
        } cleanup{directory};
        const auto &recipe = init_patch_recipes().front();
        const auto source = directory / "input.rc";
        std::string input;

        for (unsigned n = 1; n < recipe.insert_line; ++n) {
            input += "fixture line\n";
        }

        input += "untouched tail\n";
        const auto output = apply_init_patch(recipe.id, 28, input);
        {
            std::ofstream file(source, std::ios::binary);
            file << input;
        }
        PinnedFilePatch pinned{std::string(recipe.id), 28, source, sha256_bytes(input),
                               sha256_bytes(output)};
        auto wrong_profile = pinned;
        wrong_profile.scope = passion_scope;
        bool scoped = false;
        try {
            prepare_file_patches(std::vector<PinnedFilePatch>{wrong_profile});
        } catch (...) {
            scoped = true;
        }

        check(scoped, "Passion profile cannot dispatch legacy Free/init recipes");
        std::vector<PinnedFilePatch> batch{pinned};
        check(prepare_file_patches(batch) == std::vector<std::string>{output},
              "entire pinned batch verified");
        check(sha256_file(source) == pinned.input_sha256, "preparation never modifies input");
        std::vector<PinnedFilePatch> single{pinned};
        const auto draft = directory / "draft";
        publish_file_patches(single, draft);
        auto receipt = read_private_json(draft / "receipt.json");
        check(receipt.at("files").size() == 1 &&
                      receipt.at("files")[0].at("input_sha256") == pinned.input_sha256,
              "draft records verified provenance");
        check(sha256_file(draft / (pinned.id + ".output")) == pinned.output_sha256,
              "published candidate matches pin");
        const auto receipt_pin = sha256_file(draft / "receipt.json");
        bool overwrite = false;
        try {
            publish_file_patches(single, draft);
        } catch (...) {
            overwrite = true;
        }

        check(overwrite && sha256_file(draft / "receipt.json") == receipt_pin,
              "existing draft never replaced");
        bool duplicate = false;
        try {
            publish_file_patches(std::vector<PinnedFilePatch>{pinned, pinned},
                                 directory / "duplicate");
        } catch (...) {
            duplicate = true;
        }

        check(duplicate && !std::filesystem::exists(directory / "duplicate"),
              "duplicate output rejected without draft");
        auto bad_output = single;
        bad_output.front().output_sha256 = std::string(64, '0');
        const auto failed = directory / "absent-parent/failed";
        bool partial = false;
        try {
            publish_file_patches(bad_output, failed);
        } catch (...) {
            partial = true;
        }

        check(partial && !std::filesystem::exists(failed.parent_path()),
              "pin mismatch creates neither draft nor parent");
        std::atomic<bool> go = false;
        std::atomic<unsigned> successes = 0;
        const auto raced = directory / "raced";
        auto contender = [&] {
            while (!go.load()) {
                std::this_thread::yield();
            }

            try {
                publish_file_patches(single, raced);
                ++successes;
            } catch (const std::exception &) { /* Ignored: only successful racers are counted. */
            }
        };
        std::thread first(contender), second(contender);
        go = true;
        first.join();
        second.join();
        check(successes == 1 &&
                      sha256_file(raced / (pinned.id + ".output")) == pinned.output_sha256,
              "exactly one racing publisher succeeds without replacement");

        for (const auto &entry : std::filesystem::directory_iterator(directory)) {
            check(entry.path().filename().string().find(".pending-") == std::string::npos,
                  "successful publication leaves no partial directory");
        }

        for (bool input_pin : {false, true}) {
            auto invalid = batch;

            if (input_pin) {
                invalid.back().input_sha256 = std::string(64, '0');
            } else {
                invalid.back().output_sha256 = std::string(64, '0');
            }

            std::vector<std::string> published;
            bool rejected = false;
            try {
                published = prepare_file_patches(invalid);
            } catch (...) {
                rejected = true;
            }

            check(rejected && published.empty(), "later mismatch returns no partial batch");
        }

        auto invalid = batch;
        invalid.front().input_sha256 = "bad";
        bool invalid_pin = false;
        try {
            prepare_file_patches(invalid);
        } catch (...) {
            invalid_pin = true;
        }

        check(invalid_pin, "malformed SHA rejected");

        // Creating a symbolic link needs a privilege on Windows.
        if (!voyemu::os::host_windows) {
            const auto link = directory / "linked.rc";
            std::filesystem::create_symlink(source, link);
            invalid = batch;
            invalid.front().input = link;
            bool rejected_link = false;
            try {
                prepare_file_patches(invalid);
            } catch (...) {
                rejected_link = true;
            }

            check(rejected_link, "linked source rejected");
        }

        auto store = [&](const std::string &name, const std::string &bytes) {
            auto path = directory / name;
            std::ofstream file(path, std::ios::binary);
            file << bytes;
            file.close();
            check(bool(file), "fixture persisted");

            return path;
        };
        std::vector<PinnedFilePatch> all;

        for (const auto &init : init_patch_recipes()) {
            std::string before;

            for (unsigned n = 1; n < init.insert_line; ++n) {
                before += "fixture line\n";
            }

            before += "tail\n";
            const auto after = apply_init_patch(init.id, 28, before);
            all.push_back({std::string(init.id), 28, store(std::string(init.id) + ".input", before),
                           sha256_bytes(before), sha256_bytes(after)});
        }

        const auto full = prepare_file_patches(all);
        check(full.size() == all.size() && full.size() == init_patch_recipes().size(),
              "all init file artifacts prepared");
        const auto full_draft = directory / "all-files";
        publish_file_patches(all, full_draft);
        const auto full_receipt = read_private_json(full_draft / "receipt.json");
        check(full_receipt.at("files").size() == all.size(),
              "published receipt lists every file artifact");

        {
            std::ofstream file(source, std::ios::binary | std::ios::trunc);
            file << std::string(1024 * 1024 + 1, 'x');
        }
        bool oversized = false;
        try {
            prepare_file_patches(batch);
        } catch (...) {
            oversized = true;
        }

        check(oversized, "oversized input rejected before patching");
        std::cout << "pinned file batch and atomic publication passed\n";

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}
