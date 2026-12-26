#include "video_decoder_windows_registration.hpp"
#include <cstdint>
#include <iostream>
#include <stdexcept>

using namespace voyemu::os;

namespace {
void need(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

constexpr std::int32_t e_fail = static_cast<std::int32_t>(0x80004005);
constexpr std::int32_t access_denied = 5, path_not_found = 3;
constexpr std::int32_t created = 0;

void library_checks() {
    // A failed mfplat.dll load separates Windows N without the DLL in System32 from a defect
    // loading the DLL itself or one of its dependencies.
    need(library_file(0, 0) == DecoderEvidence::present,
         "an existing System32 mfplat.dll must be present");
    need(library_file(invalid_file_attributes, file_not_found) == DecoderEvidence::absent,
         "ERROR_FILE_NOT_FOUND must prove mfplat.dll absent");
    need(library_file(invalid_file_attributes, access_denied) == DecoderEvidence::error,
         "an access error must not prove mfplat.dll absent");
    need(library_file(invalid_file_attributes, path_not_found) == DecoderEvidence::error,
         "a missing System32 path must not prove mfplat.dll absent");
    need(missing_library_creation(DecoderEvidence::absent, DecoderEvidence::absent) ==
                 DecoderCreation::absent,
         "a missing mfplat.dll and unregistered class must be absence");
    need(missing_library_creation(DecoderEvidence::present, DecoderEvidence::absent) ==
                 DecoderCreation::failed,
         "a present mfplat.dll that fails to load must fail");
    need(missing_library_creation(DecoderEvidence::error, DecoderEvidence::absent) ==
                 DecoderCreation::failed,
         "a failed mfplat.dll check must fail");
    need(missing_library_creation(DecoderEvidence::absent, DecoderEvidence::present) ==
                 DecoderCreation::failed,
         "a missing mfplat.dll with a registered class must fail");
    need(missing_library_creation(DecoderEvidence::absent, DecoderEvidence::error) ==
                 DecoderCreation::failed,
         "a missing mfplat.dll with a failed class check must fail");
}

void registration_checks() {
    need(class_registration(registry_ok) == DecoderEvidence::present,
         "an existing CLSID key must be present");
    need(class_registration(registry_not_found) == DecoderEvidence::absent,
         "ERROR_FILE_NOT_FOUND must prove the CLSID absent");
    need(class_registration(access_denied) == DecoderEvidence::error,
         "an access error must not prove the CLSID absent");
    need(class_registration(path_not_found) == DecoderEvidence::error,
         "a missing CLSID path must not prove the CLSID absent");
}

void enumeration_checks() {
    need(class_enumeration(0, true, false) == DecoderEvidence::absent,
         "a complete enumeration without the CLSID must prove absence");
    need(class_enumeration(0, true, true) == DecoderEvidence::present,
         "an enumerated CLSID must contradict absence");
    need(class_enumeration(0, false, false) == DecoderEvidence::error,
         "an incomplete enumeration must be an error");
    need(class_enumeration(0, false, true) == DecoderEvidence::error,
         "an incomplete enumeration with the CLSID must be an error");
    need(class_enumeration(e_fail, true, false) == DecoderEvidence::error,
         "a failed enumeration must be an error");
}

void creation_checks() {
    constexpr auto status = decoder_class_not_registered;

    need(decoder_creation(created, DecoderEvidence::absent, DecoderEvidence::absent) ==
                 DecoderCreation::created,
         "a created decoder must pass");
    // The same REGDB_E_CLASSNOTREG must skip only when both independent checks prove absence.
    need(decoder_creation(status, DecoderEvidence::absent, DecoderEvidence::absent) ==
                 DecoderCreation::absent,
         "REGDB_E_CLASSNOTREG with confirmed absence in both checks must be absence");
    need(decoder_creation(status, DecoderEvidence::present, DecoderEvidence::absent) ==
                 DecoderCreation::failed,
         "a readable but inactive registration must fail");
    need(decoder_creation(status, DecoderEvidence::absent, DecoderEvidence::present) ==
                 DecoderCreation::failed,
         "an enumeration contradiction must fail");
    need(decoder_creation(status, DecoderEvidence::present, DecoderEvidence::present) ==
                 DecoderCreation::failed,
         "a registered and enumerated class must fail");
    need(decoder_creation(status, DecoderEvidence::error, DecoderEvidence::absent) ==
                 DecoderCreation::failed,
         "a failed registry check must fail");
    need(decoder_creation(status, DecoderEvidence::absent, DecoderEvidence::error) ==
                 DecoderCreation::failed,
         "a failed enumeration check must fail");
    need(decoder_creation(e_fail, DecoderEvidence::absent, DecoderEvidence::absent) ==
                 DecoderCreation::failed,
         "any other failed creation HRESULT must fail");
}
} // namespace

int main() try {
    library_checks();
    registration_checks();
    enumeration_checks();
    creation_checks();
    std::cout << "Windows decoder registration tests passed\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}
