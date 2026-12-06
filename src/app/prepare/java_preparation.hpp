#pragma once
#include "model.hpp"
#include <map>
#include <optional>
#include <string_view>
namespace voyemu {
enum class JavaPreparationOperation {
    plan,
    build_artifacts
};
struct JavaPreparationRuntime {
    std::filesystem::path jdk, helper, receipt;
    std::string java_sha256, helper_sha256, receipt_sha256;
    // Expected key selected by the installer, independently of the ownership receipt.
    std::string helper_cache_key;
};
struct JavaPreparationAndroidInput {
    std::filesystem::path receipt;
    std::string receipt_sha256;
};
// A file extracted for the helper with the SHA-256 it must have.
struct JavaPreparationFile {
    std::filesystem::path file;
    std::string sha256;
};
// The handoff of an installed native component: its receipt beside the output.
struct JavaPreparationNativeComponent {
    std::filesystem::path receipt;
    std::string receipt_sha256;
};
struct JavaPreparationBuildInputs {
    std::filesystem::path patch_data, sdk, key, certificate, work;
    // qinggan11-only C++ file producer handoff; Java may consume, never mutate these outputs.
    std::filesystem::path native_files_receipt;
    std::string native_files_receipt_sha256;
    std::map<std::string, JavaPreparationNativeComponent> native_components;
    // Optional public Android platform JAR overlay; installed native SDK stays immutable.
    std::filesystem::path platform;
    std::string platform_sha256;
    // The CI-built guest Java and component resources (android-java.zip) of every build request.
    std::filesystem::path guest_java;
    std::string guest_java_sha256;
    std::string patch_data_sha256, tool_manifest_sha256, key_sha256, certificate_sha256;
    // The v2 signer certificate of the base framework-res.apk, which the signing pair must match.
    std::string base_certificate_sha256;
    std::map<std::string, std::string> tool_files;
    std::map<std::string, JavaPreparationAndroidInput> android_inputs;
    // The APKs of a system base by guest path and the platform certificate of the vehicle that
    // the helper replaces with the signing pair in those it is the only signer of; both empty for
    // a profile whose base keeps its signatures.
    std::string system_base_certificate_sha256;
    std::map<std::string, JavaPreparationFile> system_base_apks;
};
struct JavaPreparationRequest {
    std::string profile, profile_sha256;
    JavaPreparationOperation operation = JavaPreparationOperation::plan;
    std::optional<JavaPreparationBuildInputs> build;
    std::string target;
    // In-memory invocation guard; never serialized into a request or result receipt.
    std::string source_snapshot;
};
// The directory artifact of the APKs that the helper signed in place of the platform signer of the
// vehicle, by path inside the system image.
inline constexpr std::string_view java_system_base_signed_artifact = "system-base:signed";
// Finite artifact-graph budget, one for every profile; plans retain their independent shorter
// limit.
int java_preparation_timeout_ms(const JavaPreparationRequest &);
// Revalidates the immutable helper cut, receipt and every dependency before invocation.
std::string java_preparation_classpath(const std::filesystem::path &root,
                                       const JavaPreparationRuntime &);
// Validates typed request inputs and produces PreparationMain schema1; no process or guest.
Json java_preparation_request(const std::filesystem::path &root, const JavaPreparationRequest &);
// Validates the native file draft of a build request against the file nodes that profile
// preparation plans; returns its receipt binding, or null for a profile without one.
Json java_preparation_native_files(const std::filesystem::path &root,
                                   const JavaPreparationRequest &);
// Validates the helper response against the pinned profile without invoking Java.
void validate_java_preparation_response(const std::filesystem::path &root,
                                        const JavaPreparationRequest &, const Json &);
// Existing D8/dexlib2 Java helper only. Java runtime or JDK25+, verified classpath,
// project-private request/log/result, bounded process. Never downloads or launches guests.
Json prepare_java_artifacts(const std::filesystem::path &root, const JavaPreparationRuntime &,
                            const JavaPreparationRequest &,
                            const std::filesystem::path &destination, int timeout_ms = 300000);
} // namespace voyemu
