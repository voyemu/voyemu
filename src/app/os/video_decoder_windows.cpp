#include "error.hpp"
#include "library.hpp"
#include "video_decoder.hpp"
#include "video_decoder_windows_registration.hpp"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>
#include <winreg.h>
// The Media Foundation GUIDs are defined here rather than linked from mfuuid.
#include <initguid.h>

#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>

namespace voyemu::os {
namespace {
// CLSID_CMSH264DecoderMFT, the H.264 decoder of Windows; Windows N without the Media Feature Pack
// has neither it nor mfplat.dll.
constexpr CLSID h264_decoder_class = {
        0x62ce7e72, 0x4c71, 0x4d20, {0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d}};
constexpr wchar_t h264_decoder_class_key[] = L"CLSID\\{62CE7E72-4C71-4D20-B15D-452831A87D9D}";
static_assert(static_cast<std::int32_t>(REGDB_E_CLASSNOTREG) == decoder_class_not_registered &&
                      ERROR_SUCCESS == registry_ok && ERROR_FILE_NOT_FOUND == registry_not_found &&
                      static_cast<DWORD>(invalid_file_attributes) == INVALID_FILE_ATTRIBUTES &&
                      ERROR_FILE_NOT_FOUND == file_not_found,
              "Windows decoder confirmation constants differ from WinAPI");
[[noreturn]] void fail(const std::string &reason) {
    throw VoyemuError("STARTUP_VIDEO", "Media Foundation " + reason);
}

[[noreturn]] void absent(const std::string &reason) {
    throw VideoDecoderAbsent("Media Foundation " + reason);
}

std::string hex(long status) {
    char code[16];

    std::snprintf(code, sizeof code, "0x%08lx", static_cast<unsigned long>(status));

    return code;
}

void checked(HRESULT status, const char *what) {
    if (FAILED(status)) {
        fail(std::string(what) + " failed with " + hex(status));
    }
}

struct Evidence {
    DecoderEvidence value = DecoderEvidence::error;
    long code = 0;
};

// A failed load of mfplat.dll must distinguish a Windows N without System32\mfplat.dll from a
// present DLL that failed to load because of a defect or a missing dependency.
Evidence system32_mfplat() {
    wchar_t directory[MAX_PATH];
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);

    if (length == 0 || length >= MAX_PATH) {
        return {DecoderEvidence::error, static_cast<long>(GetLastError())};
    }

    std::wstring file(directory, length);
    file += L"\\mfplat.dll";
    const DWORD attributes = GetFileAttributesW(file.c_str());
    const DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
    const auto state = attributes == INVALID_FILE_ATTRIBUTES
                               ? library_file(invalid_file_attributes,
                                              static_cast<std::int32_t>(error))
                               : library_file(0, static_cast<std::int32_t>(error));

    return {state, static_cast<long>(error)};
}

// Confirms whether the H.264 decoder CLSID key exists in the classes registry view COM uses.
Evidence h264_class_registration() {
    HKEY key{};
    const LONG status = RegOpenKeyExW(HKEY_CLASSES_ROOT, h264_decoder_class_key, 0, KEY_READ, &key);

    if (status == ERROR_SUCCESS) {
        RegCloseKey(key);
    }

    return {class_registration(static_cast<std::int32_t>(status)), status};
}

template <class T> struct Com {
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    T *value = nullptr;

    ~Com() {
        if (value) {
            value->Release();
        }
    }

    T **out() {
        return &value;
    }

    T *operator->() const {
        return value;
    }
};
struct Apartment {
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Apartment() {
        if (FAILED(status) && status != RPC_E_CHANGED_MODE) {
            checked(status, "COM initialization");
        }
    }

    Apartment(const Apartment &) = delete;
    Apartment &operator=(const Apartment &) = delete;

    ~Apartment() {
        if (SUCCEEDED(status)) {
            CoUninitialize();
        }
    }
};
// mfplat.dll is loaded at run time, so that Voyemu also starts where it is absent.
class MediaFoundationDecoder final : public VideoDecoder {
public:
    explicit MediaFoundationDecoder(const VideoStream &stream)
        : parameter_sets_(stream.parameter_sets) {
        if (!library_.loaded()) {
            const auto file = system32_mfplat();

            if (file.value == DecoderEvidence::absent) {
                const auto registration = h264_class_registration();

                if (missing_library_creation(file.value, registration.value) ==
                    DecoderCreation::absent) {
                    absent("mfplat.dll is absent from System32 and the H.264 decoder class is not "
                           "registered");
                }

                if (registration.value == DecoderEvidence::error) {
                    fail("cannot check the H.264 decoder class registration: " +
                         hex(registration.code));
                }

                fail("mfplat.dll is absent from System32 but the H.264 decoder class is registered");
            }

            if (file.value == DecoderEvidence::error) {
                fail("cannot check System32 mfplat.dll: " + hex(file.code));
            }

            fail("cannot load mfplat.dll: " + library_.failure());
        }

        bind(startup_, "MFStartup");
        bind(shutdown_, "MFShutdown");
        bind(create_type_, "MFCreateMediaType");
        bind(create_sample_, "MFCreateSample");
        bind(create_buffer_, "MFCreateMemoryBuffer");
        checked(startup_(MF_VERSION, MFSTARTUP_LITE), "startup");
        started_.shutdown = shutdown_;
        const auto created = CoCreateInstance(h264_decoder_class, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_IMFTransform,
                                              reinterpret_cast<void **>(decoder_.out()));

        if (created == REGDB_E_CLASSNOTREG) {
            const auto registration = h264_class_registration();
            const auto enumeration = enumerate_h264_decoders();

            if (decoder_creation(static_cast<std::int32_t>(created), registration.value,
                                 enumeration.value) == DecoderCreation::absent) {
                absent("H.264 decoder class is not registered");
            }

            if (registration.value == DecoderEvidence::error) {
                fail("cannot check the H.264 decoder class registration: " +
                     hex(registration.code));
            }

            if (enumeration.value == DecoderEvidence::error) {
                fail("cannot check the H.264 decoder class enumeration: " + hex(enumeration.code));
            }

            if (registration.value == DecoderEvidence::present) {
                fail("H.264 decoder class is registered but cannot be created");
            }

            fail("H.264 decoder class enumeration contradicts its failed creation");
        }

        checked(created, "H.264 decoder");
        Com<IMFMediaType> input;
        checked(create_type_(input.out()), "media type");
        checked(input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "media type");
        checked(input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "media type");
        checked(MFSetAttributeSize(input.value, MF_MT_FRAME_SIZE, stream.width, stream.height),
                "media type");
        checked(decoder_->SetInputType(0, input.value, 0), "H.264 input");
        select_output();
        checked(decoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "streaming");
        checked(decoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "streaming");
    }

    // The first access unit carries the parameter sets in front of its own NAL units.
    void decode(const std::vector<std::string_view> &units, const VideoPictureSink &sink) override {
        std::string bytes;

        if (first_) {
            bytes = annex_b({parameter_sets_.begin(), parameter_sets_.end()});
            first_ = false;
        }

        bytes += annex_b(units);
        Com<IMFMediaBuffer> buffer;
        checked(create_buffer_(DWORD(bytes.size()), buffer.out()), "input buffer");
        BYTE *data = nullptr;
        checked(buffer->Lock(&data, nullptr, nullptr), "input buffer");
        std::copy(bytes.begin(), bytes.end(), data);
        buffer->Unlock();
        checked(buffer->SetCurrentLength(DWORD(bytes.size())), "input buffer");
        Com<IMFSample> sample;
        checked(create_sample_(sample.out()), "input sample");
        checked(sample->AddBuffer(buffer.value), "input sample");
        // Sample times only order the input; the frame rate comes from the MP4.
        checked(sample->SetSampleTime(LONGLONG(time_++)), "input sample");
        HRESULT status = decoder_->ProcessInput(0, sample.value, 0);

        if (status == MF_E_NOTACCEPTING) {
            receive(sink);
            status = decoder_->ProcessInput(0, sample.value, 0);
        }

        checked(status, "H.264 access unit");
        receive(sink);
    }

    void flush(const VideoPictureSink &sink) override {
        checked(decoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0), "drain");
        checked(decoder_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0), "drain");
        receive(sink);
    }

private:
    template <class Function> void bind(Function &function, const char *name) {
        function = reinterpret_cast<Function>(library_.symbol(name));

        if (!function) {
            fail(std::string("lacks ") + name);
        }
    }

    // Confirms through MFTEnumEx that the standard H.264 decoder MFT is absent from an
    // unrestricted video-decoder enumeration.
    Evidence enumerate_h264_decoders() {
        decltype(&MFTEnumEx) enumerate{};

        bind(enumerate, "MFTEnumEx");
        const MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate **activates = nullptr;
        UINT32 count = 0;
        const HRESULT status = enumerate(MFT_CATEGORY_VIDEO_DECODER,
                                         static_cast<UINT32>(MFT_ENUM_FLAG_ALL), &input, nullptr,
                                         &activates, &count);
        bool complete = true, found = false;

        if (SUCCEEDED(status)) {
            if (count > 0 && !activates) {
                complete = false;
            }

            for (UINT32 index = 0; complete && index < count; ++index) {
                if (!activates[index]) {
                    complete = false;
                    continue;
                }

                GUID clsid{};

                if (FAILED(activates[index]->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &clsid))) {
                    complete = false;
                } else if (IsEqualGUID(clsid, h264_decoder_class)) {
                    found = true;
                }
            }

            for (UINT32 index = 0; activates && index < count; ++index) {
                if (activates[index]) {
                    activates[index]->Release();
                }
            }

            if (activates) {
                CoTaskMemFree(static_cast<void *>(activates));
            }
        }

        return {class_enumeration(static_cast<std::int32_t>(status), complete, found), status};
    }

    // Chooses NV12 output and learns its coded size, stride and sample size.
    void select_output() {
        for (DWORD index = 0;; ++index) {
            Com<IMFMediaType> type;
            const HRESULT status = decoder_->GetOutputAvailableType(0, index, type.out());

            if (status == MF_E_NO_MORE_TYPES) {
                fail("offers no NV12 output");
            }

            checked(status, "output type");
            GUID subtype{};

            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) ||
                !IsEqualGUID(subtype, MFVideoFormat_NV12)) {
                continue;
            }

            checked(decoder_->SetOutputType(0, type.value, 0), "NV12 output");
            UINT32 width = 0, height = 0, stride = 0;
            checked(MFGetAttributeSize(type.value, MF_MT_FRAME_SIZE, &width, &height),
                    "output size");
            width_ = width;
            height_ = height;
            stride_ = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) &&
                                      INT32(stride) >= INT32(width)
                              ? stride
                              : width;
            MFT_OUTPUT_STREAM_INFO info{};
            checked(decoder_->GetOutputStreamInfo(0, &info), "output stream");
            output_bytes_ = info.cbSize;
            provides_ = (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;

            return;
        }
    }

    // Emits every ready picture until the decoder needs more input.
    void receive(const VideoPictureSink &sink) {
        for (;;) {
            Com<IMFSample> own, provided;
            Com<IMFMediaBuffer> buffer;
            MFT_OUTPUT_DATA_BUFFER output{};

            if (!provides_) {
                checked(create_buffer_(output_bytes_, buffer.out()), "output buffer");
                checked(create_sample_(own.out()), "output sample");
                checked(own->AddBuffer(buffer.value), "output sample");
                output.pSample = own.value;
            }

            DWORD flags = 0;
            const HRESULT status = decoder_->ProcessOutput(0, 1, &output, &flags);

            if (output.pEvents) {
                output.pEvents->Release();
            }

            if (provides_) {
                provided.value = output.pSample;
            }

            if (status == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                return;
            }

            if (status == MF_E_TRANSFORM_STREAM_CHANGE) {
                select_output();
                continue;
            }

            checked(status, "H.264 picture");
            picture(output.pSample, sink);
        }
    }

    void picture(IMFSample *sample, const VideoPictureSink &sink) const {
        if (!sample) {
            fail("returned no picture");
        }

        Com<IMFMediaBuffer> buffer;
        checked(sample->ConvertToContiguousBuffer(buffer.out()), "picture buffer");
        Com<IMF2DBuffer> plane;
        BYTE *base = nullptr;
        LONG pitch = 0;
        DWORD length = 0;
        const bool two_dimensional =
                SUCCEEDED(buffer->QueryInterface(IID_IMF2DBuffer,
                                                 reinterpret_cast<void **>(plane.out()))) &&
                SUCCEEDED(plane->Lock2D(&base, &pitch));

        if (!two_dimensional) {
            checked(buffer->Lock(&base, nullptr, &length), "picture buffer");
            pitch = LONG(stride_);
        }

        const auto unlock = [&] {
            two_dimensional ? plane->Unlock2D() : buffer->Unlock();
        };

        try {
            if (pitch < LONG(width_) ||
                (!two_dimensional && length < std::size_t(pitch) * height_ / 2 * 3)) {
                fail("returned a truncated picture");
            }

            const auto *chroma = base + std::size_t(pitch) * height_;
            sink({width_, height_, base, chroma, chroma + 1, std::size_t(pitch), std::size_t(pitch),
                  2});
        } catch (...) {
            unlock();
            throw;
        }

        unlock();
    }

    struct Started {
        HRESULT(WINAPI *shutdown)() = nullptr;
        Started() = default;
        Started(const Started &) = delete;
        Started &operator=(const Started &) = delete;

        ~Started() {
            if (shutdown) {
                shutdown();
            }
        }
    };

    Library library_{"mfplat.dll"};
    Apartment apartment_;
    Started started_;
    Com<IMFTransform> decoder_;
    std::vector<std::string> parameter_sets_;
    bool first_ = true, provides_ = false;
    unsigned width_{}, height_{}, stride_{};
    DWORD output_bytes_{};
    std::uint64_t time_{};
    decltype(&::MFStartup) startup_{};
    decltype(&::MFShutdown) shutdown_{};
    decltype(&::MFCreateMediaType) create_type_{};
    decltype(&::MFCreateSample) create_sample_{};
    decltype(&::MFCreateMemoryBuffer) create_buffer_{};
};
} // namespace

std::unique_ptr<VideoDecoder> host_video_decoder(const VideoStream &stream) {
    return std::make_unique<MediaFoundationDecoder>(stream);
}
} // namespace voyemu::os
