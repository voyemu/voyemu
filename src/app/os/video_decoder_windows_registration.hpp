#pragma once
#include <cstdint>

namespace voyemu::os {
// One confirmation gathered from the Windows host about the H.264 decoder of Media Foundation.
enum class DecoderEvidence {
    absent,
    present,
    error
};
// The host decoder creation result.
enum class DecoderCreation {
    created,
    absent,
    failed
};

// Windows result values the classification depends on, as 32-bit values independent of WinAPI.
inline constexpr std::int32_t decoder_class_not_registered = static_cast<std::int32_t>(0x80040154);
inline constexpr std::int32_t registry_ok = 0, registry_not_found = 2;
inline constexpr std::int32_t invalid_file_attributes = -1, file_not_found = 2;

// System32\mfplat.dll presence after LoadLibraryEx failed: a valid attribute set means the file
// exists, so the load failed for another reason such as a missing dependency. Only
// ERROR_FILE_NOT_FOUND proves its absence.
constexpr DecoderEvidence library_file(std::int32_t attributes, std::int32_t last_error) {
    if (attributes != invalid_file_attributes) {
        return DecoderEvidence::present;
    }

    return last_error == file_not_found ? DecoderEvidence::absent : DecoderEvidence::error;
}

// A failed mfplat.dll load is the absence of the host decoder only when the DLL is confirmed
// absent from System32 and the H.264 decoder class is also confirmed not registered. A present
// DLL, a registered class or a failed check is an error.
constexpr DecoderCreation missing_library_creation(DecoderEvidence file,
                                                   DecoderEvidence registration) {
    return file == DecoderEvidence::absent && registration == DecoderEvidence::absent
                   ? DecoderCreation::absent
                   : DecoderCreation::failed;
}

// RegOpenKeyExW result for the H.264 decoder CLSID key.
constexpr DecoderEvidence class_registration(std::int32_t open_status) {
    if (open_status == registry_ok) {
        return DecoderEvidence::present;
    }

    return open_status == registry_not_found ? DecoderEvidence::absent : DecoderEvidence::error;
}

// MFTEnumEx result: only a complete successful enumeration without the standard CLSID proves
// absence. A failed or incomplete enumeration is an error, and a matching CLSID contradicts the
// failed class creation.
constexpr DecoderEvidence class_enumeration(std::int32_t status, bool complete, bool found) {
    if (status < 0 || !complete) {
        return DecoderEvidence::error;
    }

    return found ? DecoderEvidence::present : DecoderEvidence::absent;
}

// CoCreateInstance result: a successful creation wins. REGDB_E_CLASSNOTREG is absence only when
// both the registry class key and the unrestricted MFT enumeration confirm that the class is not
// registered. An existing, damaged or inactive registration and any check error are failures.
constexpr DecoderCreation decoder_creation(std::int32_t status, DecoderEvidence registration,
                                           DecoderEvidence enumeration) {
    if (status >= 0) {
        return DecoderCreation::created;
    }

    if (status == decoder_class_not_registered && registration == DecoderEvidence::absent &&
        enumeration == DecoderEvidence::absent) {
        return DecoderCreation::absent;
    }

    return DecoderCreation::failed;
}
} // namespace voyemu::os
