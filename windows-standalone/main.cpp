#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "mpd.hpp"
#include "outputs.hpp"
#include "preferences.hpp"
#include <cstring>
#include "local_audio.hpp"

#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>

#include <cmath>
#include <future>
#include <array>
#include <unordered_set>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <numeric>
#include <random>
#include <thread>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
using Rect = D2D1_RECT_F;
constexpr UINT UpdateMessage = WM_APP + 1;
constexpr UINT TrayMessage = WM_APP + 2;
constexpr UINT SearchHint = 201;

constexpr unsigned Background = 0x10151D, Panel = 0x1A222E, Now = 0x233347,
    Row = 0x212C3A, Border = 0x303B49, Text = 0xEEF2F5, Muted = 0x99A8B6,
    Accent = 0xB8F36B, Ink = 0x172316, Button = 0x263443, Selected = 0x2D3A3A;

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(size, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring windowText(HWND window) {
    int size = GetWindowTextLengthW(window);
    std::wstring result(size + 1, 0);
    result.resize(GetWindowTextW(window, result.data(), size + 1));
    return result;
}

using preferences::string;
struct Server {
    std::string host, port;
    std::wstring stream;
    std::wstring label() const { return wide(host) + L":" + wide(port); }
};

struct FillOptions {
    bool enabled = false;
    int target = 20;
};

template<class T, class Path> std::vector<T> pickTracks(
    const std::vector<T>& library, const std::vector<mpd::Track>& queue, int count, Path path) {
    if (library.empty() || count <= 0) return {};
    std::unordered_set<std::string> seen;
    seen.reserve(queue.size() + std::min<size_t>(library.size(), count));
    for (const auto& track : queue) seen.insert(track.path);
    std::vector<size_t> order(library.size());
    std::iota(order.begin(), order.end(), size_t{0});
    static thread_local std::mt19937 random(std::random_device{}());
    std::shuffle(order.begin(), order.end(), random);
    std::vector<T> picked;
    for (const auto index : order) {
        if (seen.insert(path(library[index])).second) picked.push_back(library[index]);
        if (picked.size() == static_cast<size_t>(count)) return picked;
    }
    while (picked.size() < static_cast<size_t>(count))
        picked.push_back(library[std::uniform_int_distribution<size_t>(0, library.size() - 1)(random)]);
    return picked;
}

std::wstring clockText(double seconds) {
    seconds = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 999999.0) : 0.0;
    int value = static_cast<int>(seconds);
    return std::to_wstring(value / 60) + (value % 60 < 10 ? L":0" : L":") + std::to_wstring(value % 60);
}

enum class View { Queue, Library, Search };
struct BrowseItem {
    mpd::Track track;
    bool folder = false;
};
struct Response {
    unsigned generation = 0;
    mpd::Status status;
    std::vector<mpd::Track> queue;
    std::vector<BrowseItem> items;
    unsigned viewRequest = 0;
    std::wstring notice;
    std::optional<std::vector<mpd::Output>> outputs;
    bool connected = false, close = false;
};

struct Job {
    using Action = std::function<void(mpd::Connection&, Response&)>;
    mpd::Endpoint endpoint;
    unsigned generation;
    Action action;
};

class Worker {
public:
    explicit Worker(HWND window) : window_(window), thread_([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard lock(mutex_);
            stopped_ = true;
            jobs_.clear();
        }
        changed_.notify_one();
        thread_.join();
    }

    void push(Job job) {
        {
            std::lock_guard lock(mutex_);
            if (job.action) {
                if (jobs_.size() >= 12) return;
            } else if (active_ || !jobs_.empty()) {
                return;
            }
            jobs_.push_back(std::move(job));
        }
        changed_.notify_one();
    }

    void discardQueued() {
        std::lock_guard lock(mutex_);
        jobs_.clear();
    }

    std::deque<Response> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(responses_, {});
    }

private:
    HWND window_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Job> jobs_;
    std::deque<Response> responses_;
    bool stopped_ = false, active_ = false;
    std::thread thread_;

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] { return stopped_ || !jobs_.empty(); });
                if (stopped_) return;
                active_ = true;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            Response response;
            response.generation = job.generation;
            try {
                mpd::Connection client(job.endpoint);
                if (job.action) {
                    try { job.action(client, response); }
                    catch (const std::exception& error) { response.notice = wide(error.what()); }
                }
                response.queue = mpd::tracks(client.request("playlistinfo"));
                response.status = mpd::status(client.request("status"));
                response.connected = true;
            } catch (const std::exception& error) {
                if (response.notice.empty()) response.notice = wide(error.what());
            }
            {
                std::lock_guard lock(mutex_);
                active_ = false;
                if (stopped_) return;
                responses_.push_back(std::move(response));
            }
            PostMessageW(window_, UpdateMessage, 0, 0);
        }
    }
};

enum class Action {
    Server, Previous, Stop, Toggle, Next, Seek, Volume, Random, Repeat, Consume,
    Queue, Library, Search, Parent, Find, PlayRow, DeleteRow, OpenRow, AddRow, AddFolder, Clear, Fill, SelectRow,
    AddNext, AddPlay, Settings, CloseSettings, SaveSettings, Recent, UseRecent, LocalMode, MpdMode,
    ChooseFolder, Rescan, AutoFill, ShowPath, Banner, AskPause, UpdateDb, CheckDb, Stream, ScrollSettings, ScrollList,
    About, Outputs, OutputToggle, OutputVolume, OutputPage
};

struct Hit { Rect bounds; Action action; int value = 0; };
bool contains(Rect rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}
Rect box(float x, float y, float width, float height) { return D2D1::RectF(x, y, x + width, y + height); }

class App {
public:
    App(HWND window, HINSTANCE instance) : window_(window), instance_(instance) {}
    bool initialize();
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);

private:
    HWND window_, search_ = nullptr, bannerWindow_ = nullptr;
    enum Field { Host, Port, Password, StreamUrl, FillTarget, BannerSeconds, FieldCount };
    std::array<HWND, FieldCount> fields_{};
    bool localMode_ = false, settingsOpen_ = false, sourceMenu_ = false, recentMenu_ = false;
    bool showPath_ = false, showBanner_ = false, askPause_ = false, closingAfterPause_ = false;
    bool draftAutoFill_ = false, draftPath_ = false, draftBanner_ = false, draftAskPause_ = false;
    bool changingFields_ = false;
    int bannerSeconds_ = 3, settingsScroll_ = 0, settingsMaxScroll_ = 0, nextLocalId_ = 0, bannerTrack_ = -1;
    FillOptions localFill_, remoteFill_;
    std::vector<Server> recent_;
    std::map<std::wstring, std::string> sessionPasswords_;
    std::wstring musicFolder_, streamUrl_, editingServer_;
    std::vector<std::wstring> streamCandidates_;
    bool streamEnabled_ = false, streamStarted_ = false, streamRequested_ = false;
    size_t streamCandidate_ = 0;
    std::vector<mpd::Track> localQueue_, localLibrary_;
    local::Audio audio_;
    mpd::Status localStatus_{.state = "stop", .volume = 75};
    std::atomic<unsigned> scanRevision_{0};
    unsigned activeScan_ = 0;
    std::future<std::vector<mpd::Track>> scan_;
    std::wstring pendingScan_;
    bool scanPending_ = false;
    ULONGLONG nextRemoteFill_ = 0;
    void readPreferences();
    void savePreferences();
    void loadSettingsFields();
    void showSettings();
    void closeSettings();
    bool applySettings();
    void settingsLayout(float width, float height);
    void sourceLayout(float width);
    void useServer(const Server& server);
    void rememberServer();
    void switchSource(bool local);
    void chooseFolder();
    void scanLocal();
    void pollScan();
    void localStatus();
    void playLocal(int id);
    void stepLocal(bool forward, bool ended = false);
    void fillLocal(int target, bool automatic);
    void fillRemote(int target, bool automatic);
    void addResult(int row, Action action);
    void addFolder(int row, int placement = 0);
    void folderMenu(int row, POINT screenPoint);
    void wholeAlbum(int row);
    void requestOutputs(std::string command = {});
    void outputLayout(float width, float height);
    std::vector<mpd::Output> outputs_;
    bool outputsOpen_ = false, outputsLoading_ = false;
    int outputPage_ = 0;
    void pollFolderAdd();
    std::future<std::vector<mpd::Track>> folderAdd_;
    std::atomic<unsigned> folderAddRevision_{0};
    void moveTrack(int id, int position);
    void playStream();
    void stopStream();
    void syncStream();
    void audioEvent(UINT action, unsigned token);
    void trackBanner();
    void requestClose();
    const mpd::Track* currentTrack() const;
    FillOptions& fillOptions() { return localMode_ ? localFill_ : remoteFill_; }
    HINSTANCE instance_;
    ComPtr<ID2D1Factory> factory_;
    ComPtr<IDWriteFactory> write_;
    ComPtr<ID2D1DCRenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    std::map<std::pair<int, bool>, ComPtr<IDWriteTextFormat>> formats_;
    std::unique_ptr<Worker> worker_;
    const wchar_t* fontFamily_ = L"Segoe UI";
    HFONT editFont_ = nullptr;
    HBRUSH editBackground_ = nullptr;
    mpd::Endpoint endpoint_;
    mpd::Status status_;
    std::vector<mpd::Track> queue_;
    std::vector<BrowseItem> items_;
    std::vector<Hit> hits_;
    std::wstring notice_;
    std::string folder_;
    View view_ = View::Queue;
    unsigned generation_ = 1, viewRequest_ = 0;
    int scroll_ = 0, visible_ = 1, selected_ = -1, pressedRow_ = -1, pressedId_ = -1;
    float mouseX_ = -1, mouseY_ = -1, dragStart_ = 0;
    bool connected_ = false, loading_ = false, trackingMouse_ = false, inTray_ = false;
    std::optional<Hit> slider_;
    Rect listTrack_{}, listThumb_{};
    int listScrollMax_ = 0, wheelRemainder_ = 0;
    std::optional<float> listScrollGrab_;
    void dragListScroll(float y);
    float sliderValue_ = 0;

    float scale() const { return GetDpiForWindow(window_) / 96.0f; }
    void redraw() { InvalidateRect(window_, nullptr, FALSE); }
    void resize();
    void paint();
    void layout(float width, float height);
    void brush(unsigned color) { brush_->SetColor(D2D1::ColorF(color)); }
    void surface(Rect rect, unsigned color, float radius = 0, unsigned outline = 0);
    void text(std::wstring_view value, Rect rect, int size, unsigned color = Text, bool bold = false, bool centered = false);
    void triangle(float x, float y, float side, bool reverse, unsigned color);
    void transportIcon(std::wstring_view symbol, Rect rect, unsigned color);
    void button(std::wstring_view label, Rect rect, Action action, bool active = false, int value = 0);
    void toggle(std::wstring_view label, float x, float y, float width, bool on, Action action);
    void bar(Rect rect, double value, Action action, bool enabled, int slot = 0);
    void sliderCommit(const Hit& hit, float value);
    void enqueue(Job::Action action = {}) { worker_->push({endpoint_, generation_, std::move(action)}); }
    void command(std::string command);
    void update();
    void useView(View view);
    void browse(std::string path);
    void search();
    void act(Hit hit, float x);
    void media(UINT command);
    void setTray(bool visible);
    float width() const {
        RECT rect{};
        GetClientRect(window_, &rect);
        return rect.right / scale();
    }
};

bool App::initialize() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(write_.GetAddressOf())))) return false;
    ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(write_->GetSystemFontCollection(fonts.GetAddressOf()))) {
        for (auto family : {L"Segoe UI", L"Tahoma", L"DejaVu Sans"}) {
            UINT32 index = 0;
            BOOL found = FALSE;
            if (SUCCEEDED(fonts->FindFamilyName(family, &index, &found)) && found) {
                fontFamily_ = family;
                break;
            }
        }
    }
    readPreferences();
    search_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                              0, 0, 0, 0, window_, reinterpret_cast<HMENU>(SearchHint), instance_, nullptr);
    if (!search_) return false;
    for (size_t i = 0; i < fields_.size(); ++i) {
        DWORD style = WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL;
        if (i == Password) style |= ES_PASSWORD;
        if (i == Port || i == FillTarget || i == BannerSeconds) style |= ES_NUMBER;
        fields_[i] = CreateWindowExW(0, L"EDIT", L"", style, 0, 0, 0, 0, window_,
                                      reinterpret_cast<HMENU>(300 + i), instance_, nullptr);
        if (!fields_[i]) return false;
        SendMessageW(fields_[i], EM_SETLIMITTEXT, i == Password ? 512 : 2048, 0);
    }
    SendMessageW(search_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Titel, Interpret, Album oder Komponist"));
    SendMessageW(search_, EM_SETLIMITTEXT, 512, 0);
    editBackground_ = CreateSolidBrush(RGB(33, 44, 58));
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window_, 20, &dark, sizeof dark);
    resize();
    worker_ = std::make_unique<Worker>(window_);
    if (localMode_) {
        queue_ = std::move(localQueue_);
        status_ = localStatus_;
        connected_ = true;
        scanLocal();
    } else {
        notice_ = L"Verbindung wird aufgebaut …";
        enqueue();
    }
    SetTimer(window_, 1, 250, nullptr);
    SetTimer(window_, 2, 2000, nullptr);
    return true;
}

void App::resize() {
    RECT rect{};
    GetClientRect(window_, &rect);
    if (target_) target_->SetDpi(96 * scale(), 96 * scale());
    auto size = scale();
    SetWindowPos(search_, nullptr, int(27 * size), int((219 + (showPath_ ? 15 : 0)) * size),
                 std::max(80, int((width() - 420) * size)), int(24 * size), SWP_NOZORDER | SWP_NOACTIVATE);
    HFONT next = CreateFontW(-int(13 * size), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             0, 0, CLEARTYPE_QUALITY, 0, fontFamily_);
    SendMessageW(search_, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
    for (auto field : fields_) SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
    if (editFont_) DeleteObject(editFont_);
    editFont_ = next;
    redraw();
}

void App::surface(Rect rect, unsigned color, float radius, unsigned outline) {
    auto round = D2D1::RoundedRect(rect, radius, radius);
    brush(color);
    target_->FillRoundedRectangle(round, brush_.Get());
    if (outline) {
        brush(outline);
        target_->DrawRoundedRectangle(round, brush_.Get(), 1);
    }
}

void App::text(std::wstring_view value, Rect rect, int size, unsigned color, bool bold, bool centered) {
    auto key = std::pair{size, bold};
    auto& format = formats_[key];
    if (!format) {
        if (FAILED(write_->CreateTextFormat(fontFamily_, nullptr,
                   bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                   static_cast<float>(size), L"de-de", format.GetAddressOf()))) return;
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(write_->CreateEllipsisTrimmingSign(format.Get(), ellipsis.GetAddressOf())))
            format->SetTrimming(&trimming, ellipsis.Get());
    }
    format->SetTextAlignment(centered ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    brush(color);
    target_->DrawText(value.data(), static_cast<UINT32>(value.size()), format.Get(), rect,
                      brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void App::triangle(float x, float y, float side, bool reverse, unsigned color) {
    ComPtr<ID2D1PathGeometry> shape;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory_->CreatePathGeometry(shape.GetAddressOf())) ||
        FAILED(shape->Open(sink.GetAddressOf()))) return;
    float direction = reverse ? -1.0f : 1.0f;
    sink->BeginFigure(D2D1::Point2F(x - direction * side / 2, y - side / 2), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(x + direction * side / 2, y));
    sink->AddLine(D2D1::Point2F(x - direction * side / 2, y + side / 2));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) {
        brush(color);
        target_->FillGeometry(shape.Get(), brush_.Get());
    }
}

void App::transportIcon(std::wstring_view symbol, Rect rect, unsigned color) {
    float x = (rect.left + rect.right) / 2, y = (rect.top + rect.bottom) / 2;
    if (symbol == L"▶") triangle(x + 1, y, 13, false, color);
    else if (symbol == L"■") surface(box(x - 5, y - 5, 10, 10), color, 1);
    else if (symbol == L"Ⅱ") {
        surface(box(x - 5, y - 6, 3.5f, 12), color, 1);
        surface(box(x + 1.5f, y - 6, 3.5f, 12), color, 1);
    } else {
        const bool previous = symbol == L"⏮";
        triangle(x + (previous ? 2 : -2), y, 11, previous, color);
        surface(box(x + (previous ? -7 : 5), y - 5.5f, 2, 11), color, 0.7f);
    }
}

void App::button(std::wstring_view label, Rect rect, Action action, bool active, int value) {
    bool hover = contains(rect, mouseX_, mouseY_);
    surface(rect, active ? Accent : hover ? 0x33465A : Button, 7, active ? Accent : 0x3A4A59);
    auto foreground = active ? Ink : Text;
    if (action == Action::Previous || action == Action::Next || action == Action::Stop || action == Action::Toggle)
        transportIcon(label, rect, foreground);
    else text(label, rect, 12, foreground, active, true);
    hits_.push_back({rect, action, value});
}

void App::toggle(std::wstring_view label, float x, float y, float width, bool on, Action action) {
    surface(box(x, y + 3, 15, 15), on ? Accent : Button, 4, on ? Accent : 0x4A596A);
    if (on) {
        brush(Ink);
        target_->DrawLine(D2D1::Point2F(x + 3.5f, y + 10), D2D1::Point2F(x + 6.5f, y + 13), brush_.Get(), 1.5f);
        target_->DrawLine(D2D1::Point2F(x + 6.5f, y + 13), D2D1::Point2F(x + 11.5f, y + 7.5f), brush_.Get(), 1.5f);
    }
    text(label, box(x + 24, y, width - 24, 21), 12);
    if (connected_) hits_.push_back({box(x, y, width, 21), action});
}

void App::bar(Rect rect, double value, Action action, bool enabled, int slot) {
    if (slider_ && slider_->action == action && slider_->value == slot) value = sliderValue_;
    float length = rect.right - rect.left;
    float filled = static_cast<float>(std::clamp(std::isfinite(value) ? value : 0.0, 0.0, 1.0)) * length;
    float center = (rect.top + rect.bottom) / 2;
    surface(box(rect.left, center - 2, length, 4), 0x3D4B5F, 2);
    if (enabled) {
        if (filled > 0) surface(box(rect.left, center - 2, filled, 4), Accent, 2);
        brush(Accent);
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rect.left + filled, center), 5, 5), brush_.Get());
        hits_.push_back({rect, action, slot});
    }
}

void App::paint() {
    PAINTSTRUCT paint{};
    HDC screen = BeginPaint(window_, &paint);
    RECT client{};
    GetClientRect(window_, &client);
    if (!target_) {
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96 * scale(), 96 * scale());
        if (SUCCEEDED(factory_->CreateDCRenderTarget(&props, target_.GetAddressOf())))
            target_->CreateSolidColorBrush(D2D1::ColorF(Text), brush_.GetAddressOf());
    }
    if (target_ && brush_ && client.right && client.bottom) {
        HDC buffer = CreateCompatibleDC(screen);
        HBITMAP image = CreateCompatibleBitmap(screen, client.right, client.bottom);
        if (buffer && image) {
            HGDIOBJ original = SelectObject(buffer, image);
            if (SUCCEEDED(target_->BindDC(buffer, &client))) {
                target_->BeginDraw();
                target_->Clear(D2D1::ColorF(Background));
                hits_.clear();
                float w = client.right / scale(), h = client.bottom / scale();
                layout(w, h);
                if (settingsOpen_) settingsLayout(w, h);
                else if (sourceMenu_) sourceLayout(w);
                else if (outputsOpen_ && !localMode_) outputLayout(w, h);
                if (SUCCEEDED(target_->EndDraw()))
                    BitBlt(screen, 0, 0, client.right, client.bottom, buffer, 0, 0, SRCCOPY);
                else { brush_.Reset(); target_.Reset(); }
            }
            SelectObject(buffer, original);
        }
        if (image) DeleteObject(image);
        if (buffer) DeleteDC(buffer);
    }
    EndPaint(window_, &paint);
}

void App::layout(float w, float h) {
    surface(box(14, 11, 33, 33), Accent, 9);
    triangle(31, 27.5f, 13, false, Ink);
    text(L"MMM-UI", box(57, 8, 205, 26), 20, Text, true);
    text(localMode_ ? L"Lokaler Musikplayer" : L"MPD-Desktop-Player", box(57, 33, 205, 12), 10, Muted);
    button(L"Einstellungen", box(w - 347, 12, 108, 31), Action::Settings);
    button(localMode_ ? L"Lokale Dateien   v" : L"MPD  ·  " + wide(endpoint_.host) + L"   v",
           box(w - 231, 12, 217, 31), Action::Server);

    const auto current = std::find_if(queue_.begin(), queue_.end(), [&](const auto& track) {
        return track.id == status_.id && track.id >= 0;
    });
    float topOffset = showPath_ ? 15.0f : 0.0f;
    float transportOffset = localMode_ ? 0.0f : 46.0f;
    surface(box(14, 53, w - 28, 102 + topOffset), Now, 12, 0x3D5146);
    brush(Accent);
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(31, 68), 3, 3), brush_.Get());
    text(L"NOW PLAYING", box(40, 60, 164, 16), 11, Accent, true);
    if (status_.bitrate > 0 && status_.state != "stop") {
        surface(box(w - 115, 60, 85, 17), 0x334A3E, 6);
        text(std::to_wstring(status_.bitrate) + L" kbit/s", box(w - 115, 60, 85, 17), 10, Accent, false, true);
    }
    text(current == queue_.end() ? L"Kein Titel ausgewählt" : wide(current->title),
         box(28, 77, w - 270 - transportOffset, 26), 21, Text, true);
    if (current != queue_.end()) {
        auto detail = wide(current->artist);
        if (!current->album.empty()) detail += (detail.empty() ? L"" : L"  ·  ") + wide(current->album);
        text(detail, box(28, 104, w - 270 - transportOffset, 15), 13, 0xC1CED6);
        if (!current->composer.empty())
            text(L"Komponist  ·  " + wide(current->composer), box(28, 119, w - 270, 13), 11, Accent);
    }
    if (showPath_ && current != queue_.end())
        text(wide(current->path), box(28, 132, w - 63, 14), 10, Muted);
    button(L"⏮", box(w - 212 - transportOffset, 84, 40, 34), Action::Previous);
    button(L"■", box(w - 166 - transportOffset, 84, 40, 34), Action::Stop);
    button(status_.state == "play" ? L"Ⅱ" : L"▶", box(w - 120 - transportOffset, 84, 44, 34), Action::Toggle, true);
    button(L"⏭", box(w - 70 - transportOffset, 84, 40, 34), Action::Next);
    if (!localMode_) {
        auto stream = box(w - 70, 84, 40, 34);
        button(L"", stream, Action::Stream, streamEnabled_ || streamRequested_);
        brush(streamEnabled_ || streamRequested_ ? Ink : Text);
        float x = stream.left + 20, y = stream.top + 17;
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x - 3.5f, y + 4), 3.5f, 2.5f), brush_.Get());
        target_->DrawLine(D2D1::Point2F(x, y + 4), D2D1::Point2F(x, y - 7), brush_.Get(), 1.5f);
        target_->DrawLine(D2D1::Point2F(x, y - 7), D2D1::Point2F(x + 5, y - 4), brush_.Get(), 1.5f);
    }
    text(clockText(status_.elapsed), box(28, 133 + topOffset, 48, 16), 10, Muted);
    text(clockText(status_.duration), box(w - 68, 133 + topOffset, 40, 16), 10, Muted, false, true);
    bar(box(79, 132 + topOffset, w - 157, 17), status_.duration > 0 ? status_.elapsed / status_.duration : 0,
        Action::Seek, connected_ && status_.duration > 0);

    const float top = 163 + topOffset, right = w - 252, bottom = h - 27;
    surface(box(14, top, right - 14, bottom - top), Panel, 12, Border);
    surface(box(right + 8, top, 230, bottom - top), Panel, 12, Border);
    button(L"Warteschlange", box(25, 173 + topOffset, 112, 28), Action::Queue, view_ == View::Queue);
    button(L"Bibliothek", box(143, 173 + topOffset, 84, 28), Action::Library, view_ == View::Library);
    button(L"Suche", box(233, 173 + topOffset, 65, 28), Action::Search, view_ == View::Search);
    if (view_ == View::Queue) {
        text(std::to_wstring(queue_.size()) + L" Titel", box(27, 207 + topOffset, 160, 23), 11, Muted);
        if (connected_ && !queue_.empty())
            button(L"Leeren", box(right - 73, 206 + topOffset, 61, 25), Action::Clear);
    } else if (view_ == View::Library) {
        button(L"‹ Zurück", box(26, 207 + topOffset, 70, 26), Action::Parent);
        text(folder_.empty() ? L"Musikbibliothek" : wide(folder_), box(106, 207 + topOffset, right - 280, 26), 11, Muted);
        button(L"Diesen Ordner hinzufügen", box(right - 166, 207 + topOffset, 154, 26), Action::AddFolder, false, -1);
    } else {
        surface(box(25, 213 + topOffset, right - 112, 35), Row, 7, Border);
        button(L"Suchen", box(right - 74, 213 + topOffset, 62, 35), Action::Find, true);
        text(std::to_wstring(items_.size()) + L" Treffer · „Danach“ reiht hinter dem laufenden Titel ein",
             box(27, 249 + topOffset, right - 49, 21), 11, Muted);
    }
    float y = (view_ == View::Search ? 273 : 238) + topOffset;
    visible_ = std::max(1, static_cast<int>((bottom - y - 10) / 40));
    int count = static_cast<int>(view_ == View::Queue ? queue_.size() : items_.size());
    listScrollMax_ = std::max(0, count - visible_);
    scroll_ = std::clamp(scroll_, 0, listScrollMax_);
    if (listScrollMax_ > 0) {
        float height = bottom - y - 10;
        float thumbHeight = std::min(height, std::max(25.0f, height * visible_ / count));
        float thumbTop = y + (height - thumbHeight) * scroll_ / listScrollMax_;
        listTrack_ = box(right - 9, y, 5, height);
        listThumb_ = box(right - 9, thumbTop, 5, thumbHeight);
        surface(listTrack_, 0x263443, 3);
        surface(listThumb_, listScrollGrab_ ? Accent : 0x617181, 3);
        hits_.push_back({box(right - 11, y, 11, height), Action::ScrollList});
    }
    if (count == 0) {
        std::wstring empty = !connected_ ? L"Keine MPD-Verbindung" :
            loading_ ? L"Wird geladen …" :
            view_ == View::Queue ? L"Die Warteschlange ist leer" :
            view_ == View::Search ? L"Keine Suchergebnisse" : L"Keine Einträge";
        text(empty, box(28, y + 16, right - 50, 25), 13, Muted);
    }
    for (int i = scroll_; i < count && i < scroll_ + visible_; ++i, y += 40) {
        const auto& track = view_ == View::Queue ? queue_[i] : items_[i].track;
        bool folder = view_ != View::Queue && items_[i].folder;
        bool currentRow = view_ == View::Queue && track.id >= 0 && track.id == status_.id;
        auto rect = box(25, y, right - 37, 35);
        surface(rect, currentRow ? Selected : Row, 7, selected_ == i ? Accent : 0);
        if (view_ == View::Queue) {
            if (currentRow) triangle(40, y + 17, 7, false, Accent);
            else for (int line = -1; line <= 1; ++line)
                surface(box(36, y + 17 + line * 3, 8, 1), Muted);
            text(std::to_wstring(i + 1), box(54, y, 28, 35), 11, currentRow ? Accent : Muted);
        } else if (folder) triangle(42, y + 17, 7, false, Accent);
        else if (view_ != View::Search) surface(box(38, y + 14, 7, 7), Muted, 3);
        float start = view_ == View::Search ? 37 : 85;
        float textWidth = right - start - (view_ == View::Queue ? 166 : 225);
        text(wide(track.title), box(start, y + 2, textWidth, 17), 13, Text, true);
        auto detail = track.artist;
        if (view_ != View::Queue && !track.album.empty()) detail += (detail.empty() ? "" : " · ") + track.album;
        text(wide(detail), box(start, y + 18, textWidth, 14), 10, Muted);
        if (view_ == View::Queue && track.duration > 0)
            text(clockText(track.duration), box(right - 164, y, 47, 35), 10, Muted, false, true);
        hits_.push_back({rect, Action::SelectRow, i});
        if (view_ == View::Queue) {
            button(L"Play", box(right - 111, y + 5, 53, 25), Action::PlayRow, false, i);
            button(L"×", box(right - 51, y + 5, 30, 25), Action::DeleteRow, false, i);
        } else if (folder) {
            button(L"Öffnen", box(right - 183, y + 5, 68, 25), Action::OpenRow, false, i);
            button(L"Hinzufügen", box(right - 110, y + 5, 89, 25), Action::AddFolder, false, i);
        } else {
            button(L"Danach", box(right - 211, y + 5, 60, 25), Action::AddNext, view_ == View::Search, i);
            button(L"Hinzufügen", box(right - 146, y + 5, 75, 25), Action::AddRow, false, i);
            if (view_ == View::Search)
                button(L"Play", box(right - 66, y + 5, 45, 25), Action::AddPlay, false, i);
        }
    }

    float sx = right + 21;
    text(L"WIEDERGABE", box(sx, 178 + topOffset, 200, 19), 11, Accent, true);
    text(L"Lautstärke", box(sx, 203 + topOffset, 108, 20), 12);
    text(status_.volume < 0 ? L"–" : std::to_wstring(status_.volume) + L" %",
         box(sx + 151, 203 + topOffset, 51, 20), 11, Muted, false, true);
    bar(box(sx + 3, 229 + topOffset, 198, 17), status_.volume / 100.0, Action::Volume, connected_ && status_.volume >= 0);
    toggle(L"Zufällige Wiedergabe", sx, 258 + topOffset, 200, status_.random, Action::Random);
    toggle(L"Warteschlange wiederholen", sx, 286 + topOffset, 204, status_.repeat, Action::Repeat);
    toggle(L"Gespielte Titel entfernen", sx, 314 + topOffset, 204, status_.consume, Action::Consume);
    surface(box(sx, 349 + topOffset, 204, 1), Border);
    text(L"BIBLIOTHEK-ZUFALL", box(sx, 361 + topOffset, 202, 20), 11, Accent, true);
    auto& fill = fillOptions();
    text(fill.enabled ? L"Aktiv · mindestens " + std::to_wstring(fill.target) + L" Titel" : L"Aus · in Einstellungen aktivieren",
         box(sx, 382 + topOffset, 202, 18), 11, Muted);
    button(L"Auf 200 Titel auffüllen", box(sx, 405 + topOffset, 204, 29), Action::Fill);
    button(L"Über MMM-UI", box(sx, h - 63, 94, 29), Action::About);
    if (!localMode_) button(L"Ausgänge ▾", box(sx + 101, h - 63, 103, 29), Action::Outputs);

    auto statusText = notice_.empty() ? (connected_ ? L"MPD verbunden" : L"MPD nicht verbunden") : notice_;
    text(statusText, box(15, h - 23, w - 30, 18), 11, Muted);
}

void App::update() {
    for (auto& response : worker_->take()) {
        if (response.generation != generation_ || localMode_) continue;
        if (response.close) { DestroyWindow(window_); return; }
        const auto oldState = status_.state;
        const bool wasConnected = connected_;
        connected_ = response.connected;
        if (response.outputs) {
            outputs_ = std::move(*response.outputs);
            outputsLoading_ = false;
        } else if (!response.connected) outputsLoading_ = false;
        status_ = response.connected ? std::move(response.status) : mpd::Status{};
        if (response.connected) {
            int id = view_ == View::Queue && selected_ >= 0 && selected_ < static_cast<int>(queue_.size())
                ? queue_[selected_].id : -1;
            queue_ = std::move(response.queue);
            if (view_ == View::Queue && id >= 0) {
                auto selected = std::find_if(queue_.begin(), queue_.end(), [id](const auto& track) {
                    return track.id == id;
                });
                selected_ = selected == queue_.end() ? -1 : static_cast<int>(selected - queue_.begin());
            }
        }
        if (response.viewRequest != 0 && response.viewRequest == viewRequest_) {
            loading_ = false;
            items_ = std::move(response.items);
            scroll_ = 0;
            selected_ = -1;
        }
        if (!response.connected) loading_ = false;
        if (!response.notice.empty() || !wasConnected || !connected_) notice_ = std::move(response.notice);
        if (!connected_ || status_.state != oldState) syncStream();
        trackBanner();
    }
    redraw();
}

void App::command(std::string value) {
    if (!connected_ || localMode_) return;
    enqueue([command = std::move(value)](mpd::Connection& client, Response&) { client.request(command); });
}

void App::useView(View view) {
    if (view == view_) return;
    view_ = view;
    items_.clear();
    ++viewRequest_;
    scroll_ = 0;
    selected_ = -1;
    ShowWindow(search_, view == View::Search && !settingsOpen_ && !sourceMenu_ ? SW_SHOW : SW_HIDE);
    if (view == View::Search && !settingsOpen_ && !sourceMenu_) SetFocus(search_);
    if (view == View::Library) browse(folder_);
    redraw();
}

void App::browse(std::string path) {
    folder_ = std::move(path);
    if (localMode_) {
        items_.clear();
        selected_ = -1;
        scroll_ = 0;
        auto base = folder_.empty() ? musicFolder_ : wide(folder_);
        local::readDirectory(base, [&](const std::wstring& path, bool directory) {
            mpd::Track track;
            track.path = utf8(path);
            track.title = utf8(local::filename(path, !directory));
            items_.push_back({std::move(track), directory});
            return true;
        });
        std::map<std::string_view, mpd::Track*> displayedFiles;
        for (auto& item : items_) if (!item.folder) displayedFiles.emplace(item.track.path, &item.track);
        for (const auto& indexed : localLibrary_) {
            if (displayedFiles.empty()) break;
            if (auto match = displayedFiles.find(indexed.path); match != displayedFiles.end()) {
                auto* track = match->second;
                displayedFiles.erase(match);
                *track = indexed;
            }
        }
        std::sort(items_.begin(), items_.end(), [](const auto& a, const auto& b) {
            return a.folder != b.folder ? a.folder : StrCmpLogicalW(wide(a.track.title).c_str(), wide(b.track.title).c_str()) < 0;
        });
        loading_ = false;
        redraw();
        return;
    }
    loading_ = true;
    items_.clear();
    scroll_ = 0;
    selected_ = -1;
    redraw();
    enqueue([path = folder_, request = ++viewRequest_](mpd::Connection& client, Response& result) {
        result.viewRequest = request;
        auto lines = client.request("lsinfo " + mpd::quote(path));
        for (const auto& line : lines) {
            auto [key, value] = mpd::field(line);
            if (key == "directory") {
                mpd::Track directory;
                directory.path = value;
                directory.title = value.substr(value.find_last_of('/') + 1);
                result.items.push_back({std::move(directory), true});
            }
        }
        for (auto& track : mpd::tracks(lines)) result.items.push_back({std::move(track), false});
    });
}

void App::search() {
    auto query = utf8(windowText(search_));
    if (localMode_ && !query.empty()) {
        auto word = wide(query);
        auto contains = [&](const std::string& value) {
            auto field = wide(value);
            return !field.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
                FIND_FROMSTART | NORM_IGNORECASE, field.data(), static_cast<int>(field.size()),
                word.data(), static_cast<int>(word.size()), nullptr, nullptr, nullptr, 0) >= 0;
        };
        items_.clear();
        for (const auto& track : localLibrary_) {
            if (contains(track.title) || contains(track.artist) || contains(track.album) || contains(track.composer))
                items_.push_back({track, false});
            if (items_.size() == 500) break;
        }
        selected_ = -1;
        scroll_ = 0;
        loading_ = false;
        redraw();
        return;
    }
    if (query.empty()) {
        items_.clear();
        ++viewRequest_;
        loading_ = false;
        redraw();
        return;
    }
    loading_ = true;
    items_.clear();
    redraw();
    enqueue([query, request = ++viewRequest_](mpd::Connection& client, Response& result) {
        result.viewRequest = request;
        auto tracks = mpd::tracks(client.request("search any " + mpd::quote(query) + " window 0:500"));
        for (auto& track : tracks) result.items.push_back({std::move(track), false});
    });
}

void App::media(UINT code) {
    if (!connected_) return;
    if (localMode_) {
        if (code == APPCOMMAND_MEDIA_NEXTTRACK) stepLocal(true);
        else if (code == APPCOMMAND_MEDIA_PREVIOUSTRACK) stepLocal(false);
        else if (code == APPCOMMAND_MEDIA_STOP) {
            audio_.clear();
            status_.state = "stop";
            status_.elapsed = 0;
        } else {
            if (code == APPCOMMAND_MEDIA_PLAY_PAUSE)
                code = status_.state == "play" || status_.state == "loading" ? APPCOMMAND_MEDIA_PAUSE : APPCOMMAND_MEDIA_PLAY;
            if (code == APPCOMMAND_MEDIA_PAUSE && audio_.valid()) {
                status_.state = "pause";
                audio_.pause();
            } else if (code == APPCOMMAND_MEDIA_PLAY && status_.state != "play" && status_.state != "loading") {
                if (audio_.valid() && status_.state == "pause") {
                    status_.state = "loading";
                    audio_.play();
                } else if (!queue_.empty()) playLocal(currentTrack() ? status_.id : queue_.front().id);
            }
        }
        redraw();
        return;
    }
    if (code == APPCOMMAND_MEDIA_NEXTTRACK) command("next");
    else if (code == APPCOMMAND_MEDIA_PREVIOUSTRACK) command("previous");
    else if (code == APPCOMMAND_MEDIA_STOP) command("stop");
    else if (code == APPCOMMAND_MEDIA_PLAY) command(status_.state == "pause" ? "pause 0" : "play");
    else if (code == APPCOMMAND_MEDIA_PAUSE) command("pause 1");
    else if (code == APPCOMMAND_MEDIA_PLAY_PAUSE) {
        enqueue([](mpd::Connection& client, Response&) {
            const auto state = mpd::status(client.request("status")).state;
            client.request(state == "play" ? "pause 1" : state == "pause" ? "pause 0" : "play");
        });
    }
}

void App::sliderCommit(const Hit& hit, float value) {
    if (localMode_) {
        if (hit.action == Action::Volume) {
            status_.volume = std::lround(100 * value);
            audio_.volume(value);
            savePreferences();
        } else if (hit.action == Action::Seek && audio_.valid()) audio_.seek(status_.duration * value);
        redraw();
        return;
    }
    if (hit.action == Action::OutputVolume && hit.value >= 0 && hit.value < static_cast<int>(outputs_.size())) {
        const auto& output = outputs_[hit.value];
        const auto level = std::lround(100 * value);
        if (!output.command.empty() && level != output.volume) requestOutputs(output.command + " " + std::to_string(level));
        return;
    }
    if (hit.action == Action::Volume) command("setvol " + std::to_string(std::lround(100 * value)));
    if (hit.action == Action::Seek && status_.id >= 0 && std::isfinite(status_.duration)) {
        auto millis = std::lround(std::clamp(status_.duration, 0.0, 999999.0) * value * 1000);
        auto part = std::to_string(1000 + millis % 1000).substr(1);
        command("seekid " + std::to_string(status_.id) + " " + std::to_string(millis / 1000) + "." + part);
    }
}

void App::dragListScroll(float y) {
    if (!listScrollGrab_ || listScrollMax_ == 0) return;
    float travel = (listTrack_.bottom - listTrack_.top) - (listThumb_.bottom - listThumb_.top);
    if (travel <= 0) return;
    float position = (y - listTrack_.top - *listScrollGrab_) / travel;
    scroll_ = static_cast<int>(std::lround(std::clamp(position, 0.0f, 1.0f) * listScrollMax_));
}

void App::act(Hit hit, float x) {
    switch (hit.action) {
    case Action::About:
        MessageBoxW(window_, L"MMM-UI 0.2.3 · Native Windows-App\n\n"
            L"Lokale Musik, MPD und OwnTone. Einzelne Audioausgänge schalten und regeln. "
            L"Ganze Ordner einreihen und die Warteschlange mit Infinite Shuffle auffüllen.",
            L"Über MMM-UI", MB_OK | MB_ICONINFORMATION);
        break;
    case Action::Outputs:
        if (localMode_) break;
        outputsOpen_ = !outputsOpen_;
        ShowWindow(search_, outputsOpen_ || view_ != View::Search ? SW_HIDE : SW_SHOW);
        if (outputsOpen_) { outputPage_ = 0; requestOutputs(); }
        break;
    case Action::OutputPage: outputPage_ += hit.value; break;
    case Action::OutputToggle:
        if (hit.value >= 0 && hit.value < static_cast<int>(outputs_.size()) && !outputsLoading_) {
            const auto& output = outputs_[hit.value];
            requestOutputs(std::string(output.enabled ? "disableoutput " : "enableoutput ") + output.id);
        }
        break;
    case Action::Server:
        sourceMenu_ = !sourceMenu_;
        ShowWindow(search_, sourceMenu_ || view_ != View::Search ? SW_HIDE : SW_SHOW);
        break;
    case Action::Settings: showSettings(); break;
    case Action::CloseSettings: closeSettings(); break;
    case Action::SaveSettings: if (applySettings()) closeSettings(); break;
    case Action::Recent: recentMenu_ = !recentMenu_; break;
    case Action::UseRecent:
        if (settingsOpen_) {
            recentMenu_ = false;
            changingFields_ = true;
            if (hit.value >= 0 && hit.value < static_cast<int>(recent_.size())) {
                const auto& entry = recent_[hit.value];
                editingServer_ = entry.label();
                SetWindowTextW(fields_[Host], wide(entry.host).c_str());
                SetWindowTextW(fields_[Port], wide(entry.port).c_str());
                SetWindowTextW(fields_[Password], wide(sessionPasswords_[entry.label()]).c_str());
                SetWindowTextW(fields_[StreamUrl], entry.stream.c_str());
            } else {
                editingServer_.clear();
                SetWindowTextW(fields_[Password], L"");
                SetWindowTextW(fields_[StreamUrl], L"");
                SetFocus(fields_[Host]);
            }
            changingFields_ = false;
        } else {
            sourceMenu_ = false;
            if (hit.value >= 0 && hit.value < static_cast<int>(recent_.size())) useServer(recent_[hit.value]);
        }
        break;
    case Action::LocalMode:
        sourceMenu_ = false;
        switchSource(true);
        if (musicFolder_.empty()) showSettings();
        break;
    case Action::MpdMode:
        sourceMenu_ = false;
        switchSource(false);
        showSettings();
        break;
    case Action::ChooseFolder:
        sourceMenu_ = false;
        switchSource(true);
        chooseFolder();
        break;
    case Action::Rescan: scanLocal(); break;
    case Action::AutoFill: draftAutoFill_ = !draftAutoFill_; break;
    case Action::ShowPath: draftPath_ = !draftPath_; break;
    case Action::Banner: draftBanner_ = !draftBanner_; break;
    case Action::AskPause: draftAskPause_ = !draftAskPause_; break;
    case Action::ScrollList:
        listScrollGrab_ = mouseY_ >= listThumb_.top && mouseY_ < listThumb_.bottom
            ? mouseY_ - listThumb_.top : (listThumb_.bottom - listThumb_.top) / 2;
        SetCapture(window_);
        dragListScroll(mouseY_);
        break;
    case Action::ScrollSettings:
        settingsScroll_ = std::lround(settingsMaxScroll_ * std::clamp((mouseY_ - hit.bounds.top) /
            (hit.bounds.bottom - hit.bounds.top), 0.0f, 1.0f));
        break;
    case Action::UpdateDb:
        enqueue([](mpd::Connection& client, Response& result) {
            client.request("update");
            result.notice = L"MPD-Datenbank wird aktualisiert";
        });
        break;
    case Action::CheckDb:
        enqueue([](mpd::Connection& client, Response& result) {
            for (const auto& line : client.request("stats")) {
                auto [key, value] = mpd::field(line);
                if (key == "songs") result.notice = L"MPD-Bibliothek · " + wide(value) + L" Titel";
            }
        });
        break;
    case Action::Stream:
        if (streamRequested_) stopStream();
        else {
            auto host = wide(endpoint_.host);
            if (host.find(L':') != host.npos && !host.starts_with(L"[")) host = L"[" + host + L"]";
            streamCandidates_ = streamUrl_.empty() ? std::vector<std::wstring>{
                L"http://" + host + L":8000/", L"http://" + host + L":3689/stream.mp3"} :
                std::vector<std::wstring>{streamUrl_};
            streamCandidate_ = 0;
            playStream();
        }
        break;
    case Action::Previous: media(APPCOMMAND_MEDIA_PREVIOUSTRACK); break;
    case Action::Stop: media(APPCOMMAND_MEDIA_STOP); break;
    case Action::Toggle: if (connected_) media(APPCOMMAND_MEDIA_PLAY_PAUSE); break;
    case Action::Next: media(APPCOMMAND_MEDIA_NEXTTRACK); break;
    case Action::Seek:
    case Action::OutputVolume:
    case Action::Volume:
        slider_ = hit;
        sliderValue_ = std::clamp((x - hit.bounds.left) / (hit.bounds.right - hit.bounds.left), 0.0f, 1.0f);
        SetCapture(window_);
        break;
    case Action::Random:
    case Action::Repeat:
    case Action::Consume: {
        bool& value = hit.action == Action::Random ? status_.random : hit.action == Action::Repeat ? status_.repeat : status_.consume;
        if (localMode_) { value = !value; savePreferences(); }
        else command(std::string(hit.action == Action::Random ? "random" : hit.action == Action::Repeat ? "repeat" : "consume") +
                     (value ? " 0" : " 1"));
        break;
    }
    case Action::Queue: useView(View::Queue); break;
    case Action::Library: useView(View::Library); break;
    case Action::Search: useView(View::Search); break;
    case Action::Parent: {
        if (localMode_) {
            auto parent = local::parent(wide(folder_));
            if (local::directoryPrefix(parent) == local::directoryPrefix(musicFolder_)) parent.clear();
            browse(utf8(parent));
        } else {
            auto slash = folder_.find_last_of('/');
            browse(slash == folder_.npos ? "" : folder_.substr(0, slash));
        }
        break;
    }
    case Action::Find: search(); break;
    case Action::SelectRow:
        selected_ = hit.value;
        if (view_ == View::Queue && connected_ && hit.value < static_cast<int>(queue_.size())) {
            pressedRow_ = hit.value;
            pressedId_ = queue_[hit.value].id;
            dragStart_ = mouseY_;
            SetCapture(window_);
        }
        break;
    case Action::PlayRow:
    case Action::DeleteRow:
        if (hit.value >= 0 && hit.value < static_cast<int>(queue_.size()) && queue_[hit.value].id >= 0) {
            int id = queue_[hit.value].id;
            if (!localMode_) command((hit.action == Action::PlayRow ? "playid " : "deleteid ") + std::to_string(id));
            else if (hit.action == Action::PlayRow) playLocal(id);
            else {
                if (id == status_.id) {
                    audio_.clear();
                    status_.id = -1;
                    status_.state = "stop";
                    status_.elapsed = status_.duration = 0;
                }
                queue_.erase(queue_.begin() + hit.value);
                selected_ = -1;
                savePreferences();
                if (localFill_.enabled) fillLocal(localFill_.target, true);
            }
        }
        break;
    case Action::OpenRow:
        if (hit.value >= 0 && hit.value < static_cast<int>(items_.size())) {
            if (items_[hit.value].folder) browse(items_[hit.value].track.path);
            else addResult(hit.value, view_ == View::Search ? Action::AddNext : Action::AddRow);
        }
        break;
    case Action::AddFolder:
        if (!localMode_) { POINT point{}; GetCursorPos(&point); folderMenu(hit.value, point); }
        else addFolder(hit.value);
        break;
    case Action::AddRow:
    case Action::AddNext:
    case Action::AddPlay:
        addResult(hit.value, hit.action);
        break;
    case Action::Clear:
        if (MessageBoxW(window_, L"Alle Titel aus der Warteschlange entfernen?",
                        L"Warteschlange leeren", MB_YESNO | MB_DEFBUTTON2) == IDYES) {
            if (!localMode_) command("clear");
            else {
                audio_.clear();
                queue_.clear();
                status_.state = "stop";
                status_.id = -1;
                status_.elapsed = status_.duration = 0;
                selected_ = -1;
                savePreferences();
            }
        }
        break;
    case Action::Fill:
        if (localMode_) fillLocal(200, false);
        else if (connected_) fillRemote(200, false);
        break;
    }
    redraw();
}

void App::setTray(bool visible) {
    if (visible == inTray_) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof data;
    data.hWnd = window_;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(10));
    data.uCallbackMessage = TrayMessage;
    lstrcpynW(data.szTip, L"MMM-UI", ARRAYSIZE(data.szTip));
    if (visible && !Shell_NotifyIconW(NIM_ADD, &data)) return;
    if (!visible) Shell_NotifyIconW(NIM_DELETE, &data);
    inTray_ = visible;
}

LRESULT App::handle(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT: if (factory_) { paint(); return 0; } break;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: if (search_) resize(); return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize = {static_cast<LONG>(730 * scale()), static_cast<LONG>(510 * scale())};
        return 0;
    }
    case WM_DPICHANGED: {
        const auto* rect = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window_, nullptr, rect->left, rect->top, rect->right - rect->left,
                     rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_COMMAND:
        if (settingsOpen_ && !changingFields_ && HIWORD(wParam) == EN_CHANGE &&
            (reinterpret_cast<HWND>(lParam) == fields_[Host] || reinterpret_cast<HWND>(lParam) == fields_[Port])) {
            auto label = windowText(fields_[Host]) + L":" + windowText(fields_[Port]);
            if (label != editingServer_) {
                editingServer_.clear();
                SetWindowTextW(fields_[Password], L"");
                SetWindowTextW(fields_[StreamUrl], L"");
                redraw();
            }
        }
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (auto child = reinterpret_cast<HWND>(lParam); child == search_ ||
            std::find(fields_.begin(), fields_.end(), child) != fields_.end()) {
            auto dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, RGB(238, 242, 245));
            SetBkColor(dc, RGB(33, 44, 58));
            return reinterpret_cast<LRESULT>(editBackground_);
        }
        break;
    case WM_TIMER:
        if (wParam == 1) {
            pollScan();
            pollFolderAdd();
            localStatus();
        } else if (wParam == 2) {
            if (localMode_) {
                if (localFill_.enabled && static_cast<int>(queue_.size()) < localFill_.target)
                    fillLocal(localFill_.target, true);
            } else if (!closingAfterPause_) {
                if (remoteFill_.enabled && connected_ && static_cast<int>(queue_.size()) < remoteFill_.target &&
                    GetTickCount64() >= nextRemoteFill_) fillRemote(remoteFill_.target, true);
                else enqueue();
            }
        } else if (wParam == 3) {
            KillTimer(window_, 3);
            if (bannerWindow_) ShowWindow(bannerWindow_, SW_HIDE);
        } else if (wParam == 4) {
            DestroyWindow(window_);
        } else if (wParam == 5) {
            if (streamRequested_ && !streamStarted_) { ++streamCandidate_; playStream(); }
        }
        return 0;
    case local::AudioMessage: audioEvent(static_cast<UINT>(wParam), static_cast<unsigned>(lParam)); return 0;
    case WM_CLOSE: requestClose(); return 0;
    case UpdateMessage: if (worker_) update(); return 0;
    case WM_MOUSEMOVE: {
        mouseX_ = GET_X_LPARAM(lParam) / scale();
        mouseY_ = GET_Y_LPARAM(lParam) / scale();
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tracking{sizeof tracking, TME_LEAVE, window_, 0};
            trackingMouse_ = TrackMouseEvent(&tracking) != FALSE;
        }
        dragListScroll(mouseY_);
        if (slider_)
            sliderValue_ = std::clamp((mouseX_ - slider_->bounds.left) /
                (slider_->bounds.right - slider_->bounds.left), 0.0f, 1.0f);
        redraw();
        return 0;
    }
    case WM_MOUSELEAVE: trackingMouse_ = false; mouseX_ = mouseY_ = -1; redraw(); return 0;
    case WM_RBUTTONUP: {
        if ((view_ != View::Queue && (localMode_ || view_ != View::Library)) || settingsOpen_ || sourceMenu_ || outputsOpen_) return 0;
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const float x=point.x / scale(), y=point.y / scale();
        auto item = std::find_if(hits_.begin(), hits_.end(), [&](const Hit& hit) {
            return hit.action == Action::SelectRow && contains(hit.bounds, x, y);
        });
        if (item != hits_.end()) {
            ClientToScreen(window_, &point);
            if (view_ == View::Queue) {
                int row = item->value;
                if (row < 0 || row >= static_cast<int>(queue_.size())) return 0;
                int id = queue_[row].id;
                HMENU menu = CreatePopupMenu();
                if (menu) {
                    AppendMenuW(menu, MF_STRING, 1, L"Whole Album");
                    auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
                    DestroyMenu(menu);
                    if (choice == 1) {
                        auto selected = std::find_if(queue_.begin(), queue_.end(), [&](const auto& track){return track.id == id;});
                        if (selected != queue_.end()) wholeAlbum(static_cast<int>(selected - queue_.begin()));
                    }
                }
            } else folderMenu(item->value, point);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        SetFocus(window_);
        mouseX_ = GET_X_LPARAM(lParam) / scale();
        mouseY_ = GET_Y_LPARAM(lParam) / scale();
        auto hit = std::find_if(hits_.rbegin(), hits_.rend(), [&](const Hit& item) {
            return contains(item.bounds, mouseX_, mouseY_);
        });
        if (hit != hits_.rend()) {
            Hit copy = *hit;
            if (message == WM_LBUTTONDBLCLK) {
                if (copy.action != Action::SelectRow) return 0;
                copy.action = view_ == View::Queue ? Action::PlayRow : Action::OpenRow;
            }
            act(copy, mouseX_);
        } else if (sourceMenu_ || recentMenu_) {
            sourceMenu_ = recentMenu_ = false;
            if (view_ == View::Search && !settingsOpen_) ShowWindow(search_, SW_SHOW);
            redraw();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        float x = GET_X_LPARAM(lParam) / scale(), y = GET_Y_LPARAM(lParam) / scale();
        if (slider_) {
            auto hit = *slider_;
            slider_.reset();
            sliderCommit(hit, std::clamp((x - hit.bounds.left) / (hit.bounds.right - hit.bounds.left), 0.0f, 1.0f));
        }
        if (listScrollGrab_) {
            dragListScroll(y);
            listScrollGrab_.reset();
        }
        if (pressedId_ >= 0 && std::abs(y - dragStart_) >= 8) {
            auto hit = std::find_if(hits_.begin(), hits_.end(), [&](const Hit& item) {
                return item.action == Action::SelectRow && contains(item.bounds, x, y);
            });
            if (hit != hits_.end() && hit->value != pressedRow_)
                moveTrack(pressedId_, hit->value);
        }
        pressedId_ = pressedRow_ = -1;
        if (GetCapture() == window_) ReleaseCapture();
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED:
        slider_.reset();
        listScrollGrab_.reset();
        pressedId_ = pressedRow_ = -1;
        redraw();
        return 0;
    case WM_MOUSEWHEEL: {
        if (sourceMenu_ || recentMenu_) return 0;
        wheelRemainder_ += GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = wheelRemainder_ / WHEEL_DELTA;
        wheelRemainder_ %= WHEEL_DELTA;
        if (settingsOpen_) settingsScroll_ = std::clamp(settingsScroll_ - steps * 54, 0, settingsMaxScroll_);
        else {
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            const int amount = lines == WHEEL_PAGESCROLL ? visible_ : static_cast<int>(lines);
            scroll_ = std::clamp(scroll_ - steps * amount, 0, listScrollMax_);
        }
        if (steps) redraw();
        return 0;
    }
    case WM_KEYDOWN: {
        if (outputsOpen_ && wParam == VK_ESCAPE) {
            act({{}, Action::Outputs}, 0); redraw(); return 0;
        }
        if (settingsOpen_) {
            if (wParam == VK_ESCAPE) {
                if (recentMenu_) { recentMenu_ = false; redraw(); }
                else closeSettings();
            } else if (wParam == VK_RETURN) {
                if (applySettings()) closeSettings();
                else redraw();
            } else if (wParam == VK_PRIOR || wParam == VK_NEXT) {
                settingsScroll_ += wParam == VK_PRIOR ? -150 : 150;
                redraw();
            }
            return 0;
        }
        if (sourceMenu_ && wParam == VK_ESCAPE) {
            sourceMenu_ = false;
            if (view_ == View::Search) ShowWindow(search_, SW_SHOW);
            redraw();
            return 0;
        }
        int count = static_cast<int>(view_ == View::Queue ? queue_.size() : items_.size());
        if (wParam == VK_SPACE && connected_) media(APPCOMMAND_MEDIA_PLAY_PAUSE);
        else if (wParam == VK_DELETE && view_ == View::Queue && selected_ >= 0)
            act({{}, Action::DeleteRow, selected_}, 0);
        else if (wParam == VK_RETURN && selected_ >= 0)
            act({{}, view_ == View::Queue ? Action::PlayRow : Action::OpenRow, selected_}, 0);
        else if (wParam == VK_PRIOR || wParam == VK_NEXT || wParam == VK_HOME || wParam == VK_END) {
            if (wParam == VK_HOME) scroll_ = 0;
            else if (wParam == VK_END) scroll_ = listScrollMax_;
            else scroll_ = std::clamp(scroll_ + (wParam == VK_PRIOR ? -visible_ : visible_), 0, listScrollMax_);
            redraw();
        } else if ((wParam == VK_UP || wParam == VK_DOWN) && count) {
            selected_ = std::clamp(selected_ + (wParam == VK_UP ? -1 : 1), 0, count - 1);
            scroll_ = std::min(scroll_, selected_);
            if (selected_ >= scroll_ + visible_) scroll_ = selected_ - visible_ + 1;
            redraw();
        } else if (wParam == 'F' && GetKeyState(VK_CONTROL) < 0) useView(View::Search);
        else if (wParam == VK_F2) showSettings();
        else if (wParam == VK_F5) {
            if (view_ == View::Library) browse(folder_);
            else if (view_ == View::Search) search();
            else enqueue();
        } else return DefWindowProcW(window_, message, wParam, lParam);
        return 0;
    }
    case WM_APPCOMMAND: {
        UINT command = GET_APPCOMMAND_LPARAM(lParam);
        if (command == APPCOMMAND_MEDIA_PLAY_PAUSE || command == APPCOMMAND_MEDIA_PLAY ||
            command == APPCOMMAND_MEDIA_PAUSE || command == APPCOMMAND_MEDIA_STOP ||
            command == APPCOMMAND_MEDIA_PREVIOUSTRACK || command == APPCOMMAND_MEDIA_NEXTTRACK) {
            if (connected_) media(command);
            return TRUE;
        }
        break;
    }
    case WM_SYSCOMMAND:
        if (wParam == 0x170) {
            setTray(true);
            if (inTray_) ShowWindow(window_, SW_HIDE);
            return 0;
        }
        break;
    case TrayMessage:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK || lParam == WM_RBUTTONUP) {
            setTray(false);
            ShowWindow(window_, SW_RESTORE);
            SetForegroundWindow(window_);
        }
        return 0;
    case WM_DESTROY:
        for (UINT id = 1; id <= 5; ++id) KillTimer(window_, id);
        ++scanRevision_;
        ++folderAddRevision_;
        if (scan_.valid()) scan_.wait();
        if (folderAdd_.valid()) folderAdd_.wait();
        setTray(false);
        if (worker_) savePreferences();
        audio_.clear();
        if (bannerWindow_) DestroyWindow(bannerWindow_);
        worker_.reset();
        if (editFont_) DeleteObject(editFont_);
        if (editBackground_) DeleteObject(editBackground_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

#include "app_features.inl"

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return app ? app->handle(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    struct ComSession {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~ComSession() { if (SUCCEEDED(result)) CoUninitialize(); }
    } com;
    WSADATA socketData{};
    if (WSAStartup(MAKEWORD(2, 2), &socketData)) return 1;
    WNDCLASSEXW type{};
    type.cbSize = sizeof type;
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = windowProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(10));
    type.lpszClassName = L"MMM.UI.Standalone";
    if (!RegisterClassExW(&type)) { WSACleanup(); return 1; }
    HWND window = CreateWindowExW(0, type.lpszClassName, L"MMM-UI", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 1010, 680, nullptr, nullptr, instance, nullptr);
    if (!window) { WSACleanup(); return 1; }
    App app(window, instance);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
    if (!app.initialize()) {
        MessageBoxW(window, L"Die Windows-Grafikschnittstelle konnte nicht initialisiert werden.",
                    L"MMM-UI", MB_OK | MB_ICONERROR);
        DestroyWindow(window);
        WSACleanup();
        return 1;
    }
    AppendMenuW(GetSystemMenu(window, FALSE), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(GetSystemMenu(window, FALSE), MF_STRING, 0x170, L"In den Infobereich minimieren");
    ShowWindow(window, show);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && IsChild(window, message.hwnd)) {
            int id = GetDlgCtrlID(message.hwnd);
            if (id == SearchHint && message.wParam == VK_RETURN) {
                app.handle(WM_KEYDOWN, VK_F5, 0);
                continue;
            }
            if (id >= 300 && id < 306 && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE ||
                                          message.wParam == VK_PRIOR || message.wParam == VK_NEXT)) {
                app.handle(WM_KEYDOWN, message.wParam, 0);
                continue;
            }
            if (id >= 300 && id < 306 && message.wParam == VK_TAB) {
                if (auto next = GetNextDlgTabItem(window, message.hwnd, GetKeyState(VK_SHIFT) < 0)) SetFocus(next);
                continue;
            }
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    WSACleanup();
    return static_cast<int>(message.wParam);
}
