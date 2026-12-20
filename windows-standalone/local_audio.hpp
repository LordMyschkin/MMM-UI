#pragma once

#include <mfplay.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <atomic>
#include <cwctype>

namespace local {
using Microsoft::WRL::ComPtr;
constexpr UINT AudioMessage = WM_APP + 3;
constexpr UINT Ended = 1, Failed = 2, Started = 3;

class Audio {
public:
    ~Audio() {
        clear();
        if (library_) FreeLibrary(library_);
    }

    bool open(HWND owner, const std::wstring& url, double volume) {
        clear();
        if (!library_) library_ = LoadLibraryExW(L"mfplay.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library_) return false;
        using CreatePlayer = decltype(&MFPCreateMediaPlayer);
        auto address = GetProcAddress(library_, "MFPCreateMediaPlayer");
        CreatePlayer create = nullptr;
        static_assert(sizeof create == sizeof address);
        std::memcpy(&create, &address, sizeof create);
        if (!create) return false;
        ComPtr<Callback> callback;
        callback.Attach(new Callback(owner, token_));
        auto result = create(nullptr, FALSE, MFP_OPTION_FREE_THREADED_CALLBACK,
                             callback.Get(), nullptr, player_.GetAddressOf());
        if (FAILED(result)) return false;
        player_->SetVolume(static_cast<float>(std::clamp(volume, 0.0, 1.0)));
        if (SUCCEEDED(player_->CreateMediaItemFromURL(url.c_str(), FALSE, 0, nullptr))) return true;
        clear();
        return false;
    }

    void clear() {
        ++token_;
        if (player_) player_->Shutdown();
        player_.Reset();
    }

    bool valid() const { return bool(player_); }
    unsigned token() const { return token_; }
    void play() { if (player_) player_->Play(); }
    void pause() { if (player_) player_->Pause(); }
    void stop() { if (player_) player_->Stop(); }
    void volume(double volume) { if (player_) player_->SetVolume(static_cast<float>(std::clamp(volume, 0.0, 1.0))); }
    void seek(double seconds) {
        if (!player_) return;
        PROPVARIANT value{};
        value.vt = VT_I8;
        value.hVal.QuadPart = static_cast<LONGLONG>(std::clamp(seconds, 0.0, 999999.0) * 10000000);
        player_->SetPosition(GUID_NULL, &value);
    }
    double position() const { return seconds(false); }
    double duration() const { return seconds(true); }

private:
    class Callback final : public IMFPMediaPlayerCallback {
    public:
        Callback(HWND owner, unsigned token) : owner_(owner), token_(token) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override {
            if (!object) return E_POINTER;
            *object = nullptr;
            if (id != __uuidof(IUnknown) && id != __uuidof(IMFPMediaPlayerCallback)) return E_NOINTERFACE;
            *object = static_cast<IMFPMediaPlayerCallback*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
        ULONG STDMETHODCALLTYPE Release() override {
            auto remaining = --refs_;
            if (!remaining) delete this;
            return remaining;
        }
        void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* event) override {
            if (!event) return;
            UINT action = 0;
            if (FAILED(event->hrEvent) || event->eEventType == MFP_EVENT_TYPE_ERROR) action = Failed;
            else if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_CREATED) {
                auto* item = MFP_GET_MEDIAITEM_CREATED_EVENT(event);
                if (FAILED(event->pMediaPlayer->SetMediaItem(item->pMediaItem))) action = Failed;
            } else if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET) {
                if (FAILED(event->pMediaPlayer->Play())) action = Failed;
            } else if (event->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED) action = Ended;
            else if (event->eEventType == MFP_EVENT_TYPE_PLAY) action = Started;
            if (action) PostMessageW(owner_, AudioMessage, action, token_);
        }
    private:
        HWND owner_;
        unsigned token_;
        std::atomic<ULONG> refs_{1};
    };

    double seconds(bool duration) const {
        if (!player_) return 0;
        PROPVARIANT position{};
        const auto result = duration ? player_->GetDuration(GUID_NULL, &position) :
                                      player_->GetPosition(GUID_NULL, &position);
        double value = 0;
        if (SUCCEEDED(result) && position.vt == VT_I8) value = position.hVal.QuadPart / 10000000.0;
        if (SUCCEEDED(result) && position.vt == VT_UI8) value = position.uhVal.QuadPart / 10000000.0;
        PropVariantClear(&position);
        return value;
    }
    HMODULE library_ = nullptr;
    ComPtr<IMFPMediaPlayer> player_;
    unsigned token_ = 0;
};

inline std::wstring filename(std::wstring_view path, bool stem = false) {
    auto name = path.substr(path.find_last_of(L"\\/") + 1);
    auto dot = stem ? name.find_last_of(L'.') : name.npos;
    return std::wstring(name.substr(0, dot == 0 ? name.size() : dot));
}

inline std::wstring parent(std::wstring_view path) {
    auto slash = path.find_last_of(L"\\/");
    if (slash == path.npos) return {};
    return std::wstring(path.substr(0, slash == 2 && path[1] == L':' ? 3 : slash));
}

inline std::wstring directoryPrefix(std::wstring value) {
    if (!value.empty() && value.back() != L'\\' && value.back() != L'/') value += L'\\';
    return value;
}

inline mpd::Track metadata(const std::wstring& path, const auto& encode) {
    mpd::Track track;
    track.path = encode(path);
    track.title = encode(filename(path, true));
    ComPtr<IPropertyStore> properties;
    if (FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                IID_PPV_ARGS(properties.GetAddressOf())))) return track;
    auto read = [&](REFPROPERTYKEY key) {
        PROPVARIANT value{};
        std::string result;
        if (SUCCEEDED(properties->GetValue(key, &value))) {
            if (value.vt == VT_LPWSTR && value.pwszVal) result = encode(value.pwszVal);
            if (value.vt == (VT_VECTOR | VT_LPWSTR)) {
                for (ULONG i = 0; i < value.calpwstr.cElems; ++i) {
                    if (!value.calpwstr.pElems[i]) continue;
                    if (!result.empty()) result += ", ";
                    result += encode(value.calpwstr.pElems[i]);
                }
            }
        }
        PropVariantClear(&value);
        return result;
    };
    if (auto title = read(PKEY_Title); !title.empty()) track.title = std::move(title);
    track.artist = read(PKEY_Music_Artist);
    track.album = read(PKEY_Music_AlbumTitle);
    track.albumArtist = read(PKEY_Music_AlbumArtist);
    PROPVARIANT trackNumber{};
    if (SUCCEEDED(properties->GetValue(PKEY_Music_TrackNumber, &trackNumber)) && trackNumber.vt == VT_UI4)
        track.trackNumber = static_cast<int>(trackNumber.ulVal);
    PropVariantClear(&trackNumber);
    track.composer = read(PKEY_Music_Composer);
    PROPVARIANT duration{};
    if (SUCCEEDED(properties->GetValue(PKEY_Media_Duration, &duration)) && duration.vt == VT_UI8)
        track.duration = duration.uhVal.QuadPart / 10000000.0;
    PropVariantClear(&duration);
    return track;
}

inline bool audioFile(std::wstring_view name) {
    auto dot = name.find_last_of(L'.');
    if (dot == name.npos) return false;
    std::wstring extension(name.substr(dot));
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return extension == L".mp3" || extension == L".m4a" || extension == L".aac" ||
        extension == L".flac" || extension == L".wav" || extension == L".wma" ||
        extension == L".ogg" || extension == L".opus" || extension == L".aiff" || extension == L".alac";
}

template<class Visit>
void readDirectory(const std::wstring& folder, Visit visit) {
    if (folder.empty()) return;
    struct SearchHandle {
        HANDLE handle = INVALID_HANDLE_VALUE;
        ~SearchHandle() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
    };
    auto prefix = directoryPrefix(folder);
    WIN32_FIND_DATAW data{};
    SearchHandle search{FindFirstFileW((prefix + L"*").c_str(), &data)};
    if (search.handle == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring_view name = data.cFileName;
        if (name == L"." || name == L".." || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if ((directory || audioFile(name)) && !visit(prefix + data.cFileName, directory)) break;
    } while (FindNextFileW(search.handle, &data));
}

inline std::vector<mpd::Track> scan(const std::wstring& folder, const auto& encode,
                                    const std::atomic<unsigned>& revision, unsigned version) {
    struct ComSession {
        HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComSession() { if (SUCCEEDED(result)) CoUninitialize(); }
    } com;
    std::vector<mpd::Track> tracks;
    std::vector<std::wstring> pending{folder};
    while (!pending.empty() && revision == version) {
        auto path = std::move(pending.back());
        pending.pop_back();
        readDirectory(path, [&](const std::wstring& entry, bool directory) {
            if (revision != version) return false;
            if (directory) pending.push_back(entry);
            else tracks.push_back(metadata(entry, encode));
            return true;
        });
    }
    return tracks;
}
}
