#include "ext4_image.hpp"
#include "error.hpp"
#include "ext4_fixture.hpp"
#include "extraction_stage.hpp"
#include "lp_image_fixture.hpp"
#include "process.hpp"
#include "profile_preparation.hpp"
#include <fstream>
#include <functional>
#include <iostream>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

static void put(std::string &bytes, std::size_t at, std::uint64_t value, unsigned width = 4) {
    for (unsigned i = 0; i < width; ++i) {
        bytes.at(at + i) = static_cast<char>(value >> (8 * i));
    }
}

static std::string fixture() {
    std::string image(8192, '\0');
    const auto super = 1024;

    put(image, super, 16);
    put(image, super + 4, 8);
    put(image, super + 20, 1);
    put(image, super + 32, 8);
    put(image, super + 40, 16);
    put(image, super + 56, 0xef53, 2);
    put(image, super + 88, 128, 2);
    put(image, super + 96, 0x42);
    put(image, 2048 + 8, 3);
    auto inode = [&](unsigned index, unsigned mode, unsigned size, unsigned physical) {
        const auto at = 3072 + (index - 1) * 128;
        put(image, at, mode, 2);
        put(image, at + 4, size);
        put(image, at + 32, 0x80000);
        put(image, at + 40, 0xf30a, 2);
        put(image, at + 42, 1, 2);
        put(image, at + 44, 4, 2);
        put(image, at + 56, 1, 2);
        put(image, at + 60, physical);
    };
    inode(2, 0040755, 1024, 5);
    inode(3, 0100644, 6, 6);
    auto entry = [&](unsigned at, unsigned id, unsigned length, const std::string &name) {
        put(image, 5120 + at, id);
        put(image, 5120 + at + 4, length, 2);
        put(image, 5120 + at + 6, name.size(), 1);
        image.replace(5120 + at + 8, name.size(), name);
    };
    entry(0, 2, 12, ".");
    entry(12, 2, 12, "..");
    entry(24, 3, 1000, "own");
    image.replace(6144, 6, "native");

    return image;
}

// A system-as-root tree with 256-byte inodes: labels inside the inodes, one file whose label and
// capability live in an attribute block, a fast symlink, an empty file and owners above 65535.
static std::string tree_fixture() {
    std::string image(64 * 1024, '\0');
    const auto super = 1024;

    put(image, super, 16);
    put(image, super + 4, 64);
    put(image, super + 20, 1);
    put(image, super + 32, 64);
    put(image, super + 40, 16);
    put(image, super + 56, 0xef53, 2);
    put(image, super + 88, 256, 2);
    put(image, super + 96, 0x42);
    put(image, 2048 + 8, 3);
    const auto at = [](unsigned id) {
        return 3072 + (id - 1) * 256;
    };
    // A data extent of one block, or none for an empty file.
    const auto node = [&](unsigned id, unsigned mode, unsigned uid, unsigned gid,
                          const std::string &content, unsigned block) {
        const auto base = at(id);
        put(image, base, mode, 2);
        put(image, base + 2, uid & 0xffff, 2);
        put(image, base + 120, uid >> 16, 2);
        put(image, base + 24, gid & 0xffff, 2);
        put(image, base + 122, gid >> 16, 2);
        put(image, base + 4, static_cast<unsigned>(content.size()));
        put(image, base + 32, 0x80000);
        put(image, base + 40, 0xf30a, 2);
        put(image, base + 42, block ? 1 : 0, 2);
        put(image, base + 44, 4, 2);

        if (block) {
            put(image, base + 56, 1, 2);
            put(image, base + 60, block);
            image.replace(std::size_t(block) * 1024, content.size(), content);
        }

        put(image, base + 128, 32, 2);
    };
    const auto label = [&](unsigned id, const std::string &context) {
        const auto base = at(id) + 160;
        const auto value = context + '\0';
        put(image, base, 0xea020000);
        put(image, base + 4, 7, 1);
        put(image, base + 5, 6, 1);
        put(image, base + 6, 64, 2);
        put(image, base + 12, static_cast<unsigned>(value.size()));
        image.replace(base + 20, 7, "selinux");
        image.replace(base + 4 + 64, value.size(), value);
    };
    const auto directory = [&](unsigned block,
                               const std::vector<std::pair<std::string, unsigned>> &children) {
        std::size_t offset = 0;

        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto &[name, id] = children[i];
            const auto length = i + 1 == children.size() ? 1024 - offset
                                                         : (8 + name.size() + 3) / 4 * 4;
            const auto base = std::size_t(block) * 1024 + offset;
            put(image, base, id);
            put(image, base + 4, static_cast<unsigned>(length), 2);
            put(image, base + 6, static_cast<unsigned>(name.size()), 1);
            image.replace(base + 8, name.size(), name);
            offset += length;
        }
    };
    node(2, 040755, 0, 0, std::string(1024, '\0'), 7);
    directory(7, {{".", 2}, {"..", 2}, {"init", 11}, {"bin", 12}, {"system", 13}});
    label(2, "u:object_r:rootfs:s0");
    node(11, 0100750, 0, 2000, "init\n", 8);
    label(11, "u:object_r:init_exec:s0");
    // A fast symlink keeps its target in the block map instead of an extent tree.
    put(image, at(12), 0120644, 2);
    put(image, at(12) + 4, 11);
    image.replace(at(12) + 40, 11, "/system/bin");
    put(image, at(12) + 128, 32, 2);
    label(12, "u:object_r:rootfs:s0");
    node(13, 040755, 0, 0, std::string(1024, '\0'), 9);
    directory(9, {{".", 13}, {"..", 2}, {"logd", 14}, {"big", 15}});
    label(13, "u:object_r:system_file:s0");
    node(14, 0100550, 1036, 1036, "logd", 10);
    // The attribute block of logd: its label and the capability of revision 2 that grants
    // CAP_SETGID, CAP_AUDIT_CONTROL and CAP_SYSLOG with the effective bit.
    put(image, at(14) + 104, 11);
    const auto block = 11 * 1024;
    const std::string logd_label = std::string("u:object_r:logd_exec:s0") + '\0';
    const std::string capability = {1, 0, 0, 2, 0x40, 0, 0, 0x40, 0, 0,
                                    0, 0, 4, 0, 0,    0, 0, 0,    0, 0};
    put(image, block, 0xea020000);
    put(image, block + 4, 1);
    put(image, block + 8, 1);
    put(image, block + 32, 7, 1);
    put(image, block + 33, 6, 1);
    put(image, block + 34, 960, 2);
    put(image, block + 40, static_cast<unsigned>(logd_label.size()));
    image.replace(block + 48, 7, "selinux");
    put(image, block + 56, 10, 1);
    put(image, block + 57, 6, 1);
    put(image, block + 58, 1000, 2);
    put(image, block + 64, 20);
    image.replace(block + 72, 10, "capability");
    image.replace(block + 960, logd_label.size(), logd_label);
    image.replace(block + 1000, capability.size(), capability);
    node(15, 0100644, 100000, 0, "", 0);
    label(15, "u:object_r:system_file:s0");

    return image;
}

int main(int argc, char **argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "--system-manifest") {
            std::cout << system_base_manifest_text(
                    read_pinned_ext4_tree(std::filesystem::canonical(argv[2]), argv[3]));

            return 0;
        }

        if (argc >= 7 && (std::string_view(argv[1]) == "--extract-logical" ||
                          std::string_view(argv[1]) == "--extract-padded-logical")) {
            std::vector<std::string> paths;

            for (int i = 6; i < argc; ++i) {
                paths.emplace_back(argv[i]);
            }

            const auto extent = std::string_view(argv[1]) == "--extract-padded-logical"
                                        ? LpDeviceExtent::padded_gpt
                                        : LpDeviceExtent::equal_gpt;
            std::cout << extract_pinned_ext4_files(std::filesystem::canonical(argv[2]), argv[3],
                                                   paths, std::filesystem::path(argv[5]),
                                                   20ULL << 30, argv[4], nullptr, nullptr, extent)
                                 .dump(2)
                      << '\n';

            return 0;
        }

        if (argc >= 6 && std::string_view(argv[1]) == "--extract-batch") {
            std::vector<std::string> paths;

            for (int i = 5; i < argc; ++i) {
                paths.emplace_back(argv[i]);
            }

            std::cout << extract_pinned_ext4_files(std::filesystem::canonical(argv[2]), argv[3],
                                                   paths, std::filesystem::path(argv[4]))
                                 .dump(2)
                      << '\n';

            return 0;
        }

        if (argc == 6 && std::string_view(argv[1]) == "--extract") {
            std::cout << extract_pinned_ext4_files(std::filesystem::canonical(argv[2]), argv[3],
                                                   {argv[4]}, std::filesystem::path(argv[5]))
                                 .dump(2)
                      << '\n';

            return 0;
        }

        const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                          ("voyemu-ext4-" + random_token());
        ensure_private_directory(root);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::filesystem::remove_all(path);
            }
        } cleanup{root};
        auto store = [&](const std::string &name, const std::string &data) {
            const auto file = root / name;
            std::ofstream out(file, std::ios::binary);
            out << data;
            out.close();

            return file;
        };
        const auto good = fixture();
        const auto file = store("good.img", good);
        const auto output = root / "good";
        const auto result = extract_pinned_ext4_files(file, sha256_bytes(good), {"/own"}, output,
                                                      0);
        check(result.at("bytes") == 6 && sha256_file(output / "own") == sha256_bytes("native") &&
                      result.at("filesystem_mounted") == false,
              "raw filesystem extent extraction exact without mount");
        // Batches of one image hash it once; a later batch rejects an image rewritten or replaced
        // with equal bytes since then before any output.
        const auto batched = store("batched.img", good);
        const auto identity = verify_pinned_ext4_image(batched, sha256_bytes(good));
        check(extract_pinned_ext4_files(batched, sha256_bytes(good), {"/own"}, root / "batch-0", 0,
                                        {}, nullptr, nullptr, LpDeviceExtent::equal_gpt, &identity)
                              .at("bytes") == 6,
              "batch with the verified identity extracts");
        auto code = [&](const std::function<void()> &work) {
            try {
                work();
            } catch (const VoyemuError &error) {
                return std::string(error.code());
            }

            return std::string();
        };
        check(code([&] {
                  (void)verify_pinned_ext4_image(batched, std::string(64, '0'));
              }) == "EXT4_IMAGE",
              "image verification accepted a wrong pin");

        for (const bool replaced : {false, true}) {
            if (replaced) {
                std::filesystem::rename(store("batched-replacement.img", good), batched);
            } else {
                std::ofstream(batched, std::ios::binary | std::ios::app).put('\0');
            }

            const auto output = root / (replaced ? "batch-replaced" : "batch-rewritten");
            check(code([&] {
                      (void)extract_pinned_ext4_files(batched, sha256_bytes(good), {"/own"}, output,
                                                      0, {}, nullptr, nullptr,
                                                      LpDeviceExtent::equal_gpt, &identity);
                  }) == "EXT4_IMAGE" &&
                          !std::filesystem::exists(output),
                  "a batch accepted an image changed since its verification");
        }

        // The receipt writer must not replace an extracted member or consume it as a pending file.
        const auto cache = root / "extractions";
        ensure_private_directory(cache);

        for (const auto *name : {"/receipt.json", "/receipt.json.pending"}) {
            const auto data = ext4_fixture::build({{"/own", "abc"}, {name, "payload"}});
            const auto collision = store("collision.img", data);
            check(code([&] {
                      extract_pinned_ext4_files(collision, sha256_bytes(data), {"/own", name},
                                                cache / "collision", 0);
                  }) == "EXT4_IMAGE" &&
                          std::filesystem::is_empty(cache),
                  "receipt collision published an incomplete extraction");
        }

        const auto pin = sha256_bytes(good);
        const std::vector<std::string> paths = {"/own"};
        const auto key = cache / sha256_bytes(Json{{"image_sha256", pin}, {"paths", paths}}.dump());
        const auto abandoned = ExtractionStage::sibling(key);
        ensure_private_directory(abandoned);
        {
            ExtractionStage stage(abandoned, {"EXT4_IMAGE"});
            std::filesystem::rename(abandoned, root / "displaced");
            ensure_private_directory(abandoned);
            std::ofstream(abandoned / "other") << "unknown";
            check(code([&] {
                      stage.publish(key, "receipt.json", result);
                  }) == "EXT4_IMAGE",
                  "replaced stage accepted");
        }
        check(!std::filesystem::exists(abandoned / "receipt.json") &&
                      sha256_file(abandoned / "other") == sha256_bytes("unknown"),
              "replacement was changed or removed");
        std::ofstream(abandoned / "receipt.json") << "incomplete";
        check(cached_native_android_inputs(cache, pin, paths).empty(), "stale stage selected");
        const auto loser = ExtractionStage::sibling(key);
        ensure_private_directory(loser);
        {
            ExtractionStage stage(loser, {"EXT4_IMAGE"});
            const auto published = extract_pinned_ext4_files(file, pin, paths, key, 0);
            check(code([&] {
                      stage.publish(key, "receipt.json", result);
                  }) == "EXT4_IMAGE" &&
                          read_private_json(key / "receipt.json") == published,
                  "concurrent extraction replaced");
        }
        check(!std::filesystem::exists(loser) &&
                      cached_native_android_inputs(cache, pin, paths) == key &&
                      sha256_file(abandoned / "receipt.json") == sha256_bytes("incomplete"),
              "retry did not publish a verified extraction alongside unknown state");

        // The inode of each requested path carries its permission bits and full owner ids.
        auto owned = good;
        put(owned, 3072 + 2 * 128 + 2, 1000, 2);
        put(owned, 3072 + 2 * 128 + 120, 1, 2);
        put(owned, 3072 + 2 * 128 + 24, 2000, 2);
        const auto owned_file = store("owned.img", owned);
        std::map<std::string, Ext4Inode> inodes;
        (void)extract_pinned_ext4_files(owned_file, sha256_bytes(owned), {"/own"}, root / "owned",
                                        0, {}, &inodes);
        check(inodes.size() == 1 && inodes.at("/own").mode == 0644 &&
                      inodes.at("/own").uid == 65536 + 1000 && inodes.at("/own").gid == 2000,
              "extracted inode mode and owner differ");
        const auto dynamic = lp_fixture::fixture(good);
        const auto dynamic_file = store("dynamic.img", dynamic);
        const auto dynamic_output = root / "dynamic";
        const auto dynamic_result = extract_pinned_ext4_files(
                dynamic_file, sha256_bytes(dynamic), {"/own"}, dynamic_output, 0, "system");
        check(dynamic_result.at("bytes") == 6 &&
                      dynamic_result.at("logical_partition") == "system" &&
                      dynamic_result.at("partition_offset") == 98304 &&
                      sha256_file(dynamic_output / "own") == sha256_bytes("native"),
              "explicit validated LP system extracts exact ext4 bytes without copying image");
        auto padded = dynamic;
        lp_fixture::metadata(padded, [](auto &m) {
            lp_fixture::field(m, 344, 126976, 8);
        });
        const auto padded_file = store("dynamic-padded.img", padded);
        const auto padded_output = root / "dynamic-padded";
        const std::map<std::string, std::uint64_t> padded_sizes = {{"/own", 6}};
        const auto padded_result = extract_pinned_ext4_files(
                padded_file, sha256_bytes(padded), {"/own"}, padded_output, 0, "system", nullptr,
                &padded_sizes, LpDeviceExtent::padded_gpt);
        check(padded_result.at("partition_offset") == 98304 &&
                      sha256_file(padded_output / "own") == sha256_bytes("native") &&
                      sha256_file(padded_file) == sha256_bytes(padded),
              "read-only extraction admits a GPT tail beyond the LP device");

        for (const auto selector : {"", "product"}) {
            const auto rejected_output =
                    root / (std::string("selector-") + (selector[0] ? selector : "default"));
            bool rejected = false;
            try {
                extract_pinned_ext4_files(dynamic_file, sha256_bytes(dynamic), {"/own"},
                                          rejected_output, 0, selector);
            } catch (...) {
                rejected = true;
            }

            check(rejected && !std::filesystem::exists(rejected_output),
                  "default strict GPT and unsupported logical selections reject before output");
        }

        auto malformed = dynamic;
        malformed.at(65536 + 12288 + 10) ^= 1;
        const auto malformed_file = store("dynamic-invalid.img", malformed);
        bool rejected_lp = false;
        try {
            extract_pinned_ext4_files(malformed_file, sha256_bytes(malformed), {"/own"},
                                      root / "invalid-lp", 0, "system");
        } catch (...) {
            rejected_lp = true;
        }

        check(rejected_lp && !std::filesystem::exists(root / "invalid-lp"),
              "invalid LP metadata rejects before extraction output");

        for (unsigned mode = 0; mode < 5; ++mode) {
            auto data = good;
            auto paths = std::vector<std::string>{"/own"};

            if (mode == 0) {
                put(data, 5120 + 24 + 4, 0, 2);
            }

            if (mode == 1) {
                put(data, 3072 + 2 * 128 + 60, 99);
            }

            if (mode == 2) {
                put(data, 3072 + 2 * 128, 0120777, 2);
            }

            if (mode == 3) {
                paths = {"/../own"};
            }

            if (mode == 4) {
                paths = {"/own", "/own"};
            }

            const auto source = store("bad-" + std::to_string(mode) + ".img", data),
                       destination = root / ("bad-" + std::to_string(mode));
            bool rejected = false;
            try {
                extract_pinned_ext4_files(source, sha256_bytes(data), paths, destination, 0);
            } catch (...) {
                rejected = true;
            }

            check(rejected && !std::filesystem::exists(destination),
                  "invalid directory/extent/alias/path rejected before output");
        }

        // A file over the 256 MiB default budget extracts only with its exact pinned size.
        auto large = good;
        const std::uint64_t large_bytes = (300ULL << 20) + 6;
        put(large, 3072 + 2 * 128 + 4, large_bytes);
        const auto large_file = store("large.img", large);

        for (unsigned mode = 0; mode < 4; ++mode) {
            const auto large_output = root / ("large-" + std::to_string(mode));
            const std::map<std::string, std::uint64_t> pinned = {
                    {"/own", mode == 1   ? large_bytes
                             : mode == 2 ? large_bytes + 1
                                         : (513ULL << 20)}};
            bool rejected = false;
            try {
                const auto receipt = extract_pinned_ext4_files(
                        large_file, sha256_bytes(large), {"/own"}, large_output, 0, {}, nullptr,
                        mode == 0 ? nullptr : &pinned);
                check(receipt.at("files").at("own").at("bytes") == large_bytes &&
                              std::filesystem::file_size(large_output / "own") == large_bytes,
                      "pinned large file extracts at its exact size");
            } catch (const VoyemuError &) {
                rejected = true;
            }

            check(rejected == (mode != 1) && (mode == 1 || !std::filesystem::exists(large_output)),
                  "large file needs its exact pinned size within the extraction maximum");
            std::filesystem::remove_all(large_output);
        }

        const auto vendor_output = root / "vendor";
        const auto vendor = extract_pinned_ext4_files(file, sha256_bytes(good), {"/vendor/own"},
                                                      vendor_output, 0, "vendor");
        check(vendor.at("logical_partition") == "vendor" && vendor.at("partition_offset") == 0 &&
                      vendor.at("files").contains("vendor/own") &&
                      sha256_file(vendor_output / "vendor/own") == sha256_bytes("native"),
              "raw vendor uses explicit mount prefix and retains provenance");

        for (unsigned mode = 0; mode < 4; ++mode) {
            const auto rejected_output = root / ("vendor-negative-" + std::to_string(mode));
            bool rejected = false;
            try {
                extract_pinned_ext4_files(file,
                                          mode == 3 ? std::string(64, 'f') : sha256_bytes(good),
                                          {mode == 0   ? "/own"
                                           : mode == 1 ? "/vendor/../own"
                                                       : "/vendor/own"},
                                          rejected_output, 0, mode == 2 ? "unknown" : "vendor");
            } catch (...) {
                rejected = true;
            }

            check(rejected && !std::filesystem::exists(rejected_output),
                  "vendor mount, traversal, unknown partition and SHA mismatch reject before output");
        }

        // The whole tree of a system partition reduces to its pinned canonical manifest.
        const auto tree = tree_fixture();
        const auto tree_file = store("tree.img", tree);
        const auto manifest =
                system_base_manifest_text(read_pinned_ext4_tree(tree_file, sha256_bytes(tree)));
        const auto expected =
                std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
                "prepare/test/fixtures/system-base/manifest.tsv";
        std::ifstream expected_stream(expected, std::ios::binary);
        const std::string expected_text((std::istreambuf_iterator<char>(expected_stream)), {});
        check(!expected_text.empty() && manifest == expected_text,
              "ext4 tree manifest differs from the live capture manifest");
        // The walk announces its total once and advances by exactly that many bytes; without a
        // pin it accepts the image and returns its digest.
        std::uint64_t total = 0, advanced = 0;
        unsigned lengths = 0;
        std::string computed;
        const auto measured = system_base_manifest_text(read_pinned_ext4_tree(
                tree_file, {},
                {[&](std::uint64_t bytes) {
                     total = bytes;
                     ++lengths;
                 },
                 [&](std::uint64_t bytes) {
                     check(lengths == 1, "tree walk advanced before its total");
                     advanced += bytes;
                 }},
                &computed));
        check(measured == manifest && computed == sha256_bytes(tree) && lengths == 1 &&
                      total == advanced && total > 2 * tree.size(),
              "tree walk progress or computed digest differs");
        std::map<std::string, Ext4Inode> labelled;
        (void)extract_pinned_ext4_files(tree_file, sha256_bytes(tree), {"/init", "/system/logd"},
                                        root / "labelled", 0, {}, &labelled);
        check(labelled.at("/init").label == "u:object_r:init_exec:s0" &&
                      labelled.at("/system/logd").label == "u:object_r:logd_exec:s0" &&
                      labelled.at("/system/logd").uid == 1036,
              "extracted inode labels from the inode and the attribute block differ");
        // A user attribute whose value lives in its own inode (ea_inode) is beside the label and
        // capability, so extraction and the tree walk pass over it.
        auto ea_inode = tree;
        put(ea_inode, 11 * 1024 + 84, 4, 1);
        put(ea_inode, 11 * 1024 + 85, 1, 1);
        put(ea_inode, 11 * 1024 + 88, 99);
        put(ea_inode, 11 * 1024 + 92, 100000);
        ea_inode.replace(11 * 1024 + 100, 4, "huge");
        const auto ea_inode_file = store("tree-ea-inode.img", ea_inode);
        std::map<std::string, Ext4Inode> ea_labelled;
        (void)extract_pinned_ext4_files(ea_inode_file, sha256_bytes(ea_inode), {"/system/logd"},
                                        root / "ea-inode", 0, {}, &ea_labelled);
        check(ea_labelled.at("/system/logd").label == "u:object_r:logd_exec:s0" &&
                      system_base_manifest_text(read_pinned_ext4_tree(
                              ea_inode_file, sha256_bytes(ea_inode))) == expected_text,
              "an ea_inode user attribute failed extraction or the tree walk");

        for (unsigned mode = 0; mode < 4; ++mode) {
            auto data = tree;

            if (mode == 0) {
                // A directory entry that loops back to the root directory.
                put(data, 9 * 1024 + 24, 2);
            }

            if (mode == 1) {
                // An attribute value outside its block.
                put(data, 11 * 1024 + 34, 1020, 2);
            }

            if (mode == 2) {
                // A capability of an unknown revision.
                put(data, 11 * 1024 + 1000, 0x05000000);
            }

            if (mode == 3) {
                // A symlink target longer than its fast area claims a missing extent tree.
                put(data, 3072 + 11 * 256 + 4, 70);
            }

            const auto source = store("tree-bad-" + std::to_string(mode) + ".img", data);
            bool rejected = false;
            try {
                (void)read_pinned_ext4_tree(source, sha256_bytes(data));
            } catch (const std::exception &) {
                rejected = true;
            }

            check(rejected, "cyclic tree, attribute bounds, capability or symlink accepted");
        }

        bool mismatch = false;
        try {
            (void)read_pinned_ext4_tree(tree_file, std::string(64, 'f'));
        } catch (const std::exception &) {
            mismatch = true;
        }

        check(mismatch, "tree walk accepted an image that differs from its pin");
        check(normalized_file_capability(std::string(
                      "\x01\x00\x00\x03\xc0\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                      "\x00\x00\x00\x00\x00\x00",
                      24)) == "permitted=00000000000000c0,inheritable=0000000000000000,"
                              "effective=1",
              "revision 3 capability with root id 0 normalizes like revision 2");
        std::cout << "native ext4 reader, exact extents, bounds and aliases guards passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}
