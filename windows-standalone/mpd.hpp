#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <charconv>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mpd {
using Lines = std::vector<std::string>;

struct Endpoint {
    std::string host = "127.0.0.1";
    std::string port = "6600";
    std::string password;
};

struct Track {
    int id = -1;
    std::string path, title, artist, album, composer;
    double duration = 0;
    std::string albumArtist;
    int trackNumber = 0, discNumber = 1;
};

struct Status {
    std::string state;
    int id = -1, volume = -1, bitrate = 0;
    double elapsed = 0, duration = 0;
    bool random = false, repeat = false, consume = false;
};

inline std::string quote(std::string_view value) {
    std::string result = "\"";
    for (char c : value) {
        if (c == '\r' || c == '\n' || c == '\0') throw std::runtime_error("Invalid MPD value");
        if (c == '\\' || c == '"') result += '\\';
        result += c;
    }
    return result + '"';
}

class Connection {
public:
    explicit Connection(const Endpoint& endpoint) {
        addrinfo options{};
        options.ai_socktype = SOCK_STREAM;
        options.ai_family = AF_UNSPEC;
        addrinfo* addresses = nullptr;
        if (getaddrinfo(endpoint.host.c_str(), endpoint.port.c_str(), &options, &addresses))
            throw std::runtime_error("Server address could not be resolved");
        for (auto* address = addresses; address; address = address->ai_next) {
            socket_ = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (socket_ == INVALID_SOCKET) continue;
            if (connectWithTimeout(*address)) break;
            closesocket(socket_);
            socket_ = INVALID_SOCKET;
        }
        freeaddrinfo(addresses);
        if (socket_ == INVALID_SOCKET) throw std::runtime_error("Connection to MPD failed");
        try {
            DWORD timeout = 2500;
            setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
            setsockopt(socket_, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
            if (!line().starts_with("OK MPD ")) throw std::runtime_error("Invalid MPD greeting");
            if (!endpoint.password.empty()) request("password " + quote(endpoint.password));
        } catch (...) {
            closesocket(socket_);
            throw;
        }
    }

    ~Connection() { closesocket(socket_); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    Lines request(std::string command) {
        command += '\n';
        size_t sent = 0;
        while (sent < command.size()) {
            int count = send(socket_, command.data() + sent, static_cast<int>(command.size() - sent), 0);
            if (count <= 0) throw std::runtime_error("MPD could not receive the command");
            sent += count;
        }
        Lines result;
        for (size_t size = 0; size < 24 * 1024 * 1024;) {
            auto value = line();
            if (value == "OK") return result;
            if (value.starts_with("ACK ")) throw std::runtime_error(value);
            size += value.size() + 1;
            result.push_back(std::move(value));
        }
        throw std::runtime_error("MPD response too large");
    }

private:
    SOCKET socket_ = INVALID_SOCKET;
    std::string buffer_;
    size_t cursor_ = 0;

    bool connectWithTimeout(const addrinfo& address) {
        u_long nonblocking = 1;
        if (ioctlsocket(socket_, FIONBIO, &nonblocking)) return false;
        int connected = connect(socket_, address.ai_addr, static_cast<int>(address.ai_addrlen));
        if (connected && WSAGetLastError() != WSAEWOULDBLOCK) return false;
        if (connected) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(socket_, &writable);
            timeval timeout{1, 200000};
            if (select(0, nullptr, &writable, nullptr, &timeout) <= 0) return false;
            int error = 0, size = sizeof error;
            if (getsockopt(socket_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) || error)
                return false;
        }
        nonblocking = 0;
        return ioctlsocket(socket_, FIONBIO, &nonblocking) == 0;
    }

    std::string line() {
        while (true) {
            if (auto end = buffer_.find('\n', cursor_); end != std::string::npos) {
                auto value = buffer_.substr(cursor_, end - cursor_);
                cursor_ = end + 1;
                return value;
            }
            buffer_.erase(0, cursor_);
            cursor_ = 0;
            if (buffer_.size() > 256 * 1024) throw std::runtime_error("MPD line too long");
            char bytes[8192];
            int count = recv(socket_, bytes, sizeof bytes, 0);
            if (count <= 0) throw std::runtime_error("MPD response timed out or the connection closed");
            buffer_.append(bytes, count);
        }
    }
};

inline std::pair<std::string_view, std::string_view> field(std::string_view line) {
    auto split = line.find(": ");
    return split == line.npos ? std::pair<std::string_view, std::string_view>{} :
        std::pair{line.substr(0, split), line.substr(split + 2)};
}

template<class T> T number(std::string_view value, T fallback = {}) {
    T number{};
    if (value.empty()) return fallback;
    const auto end = value.data() + value.size();
    auto result = std::from_chars(value.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end ? number : fallback;
}

inline std::string parentFolder(std::string_view path) {
    auto slash = path.find_last_of("/\\");
    return slash == path.npos ? std::string{} : std::string(path.substr(0, slash));
}
inline bool albumMatches(const Track& selected, const Track& other) {
    if (selected.album != other.album) return false;
    if (!selected.albumArtist.empty() && !other.albumArtist.empty()) return selected.albumArtist == other.albumArtist;
    return parentFolder(selected.path) == parentFolder(other.path) ||
        (!selected.artist.empty() && selected.artist == other.artist);
}

inline Status status(const Lines& lines) {
    Status result;
    for (const auto& line : lines) {
        const auto [key, value] = field(line);
        if (key == "state") result.state = value;
        else if (key == "songid") result.id = number(value, -1);
        else if (key == "volume") result.volume = number(value, -1);
        else if (key == "bitrate") result.bitrate = number<int>(value);
        else if (key == "elapsed") result.elapsed = number<double>(value);
        else if (key == "duration") result.duration = number<double>(value);
        else if (key == "random") result.random = value == "1";
        else if (key == "repeat") result.repeat = value == "1";
        else if (key == "consume") result.consume = value == "1";
    }
    return result;
}

inline std::vector<Track> tracks(const Lines& lines) {
    std::vector<Track> result;
    bool hasTrack = false;
    for (const auto& line : lines) {
        const auto [key, value] = field(line);
        if (key == "file") {
            hasTrack = true;
            result.emplace_back().path = value;
            result.back().title = value.substr(value.find_last_of('/') + 1);
            continue;
        }
        if (key == "directory" || key == "playlist") hasTrack = false;
        if (!hasTrack) continue;
        auto& track = result.back();
        if (key == "Id") track.id = number(value, -1);
        else if (key == "Title") track.title = value;
        else if (key == "Artist") track.artist = value;
        else if (key == "Album") track.album = value;
        else if (key == "AlbumArtist") track.albumArtist = value;
        else if (key == "Track") track.trackNumber = number<int>(value.substr(0,value.find('/')));
        else if (key == "Disc") track.discNumber = std::max(1,number<int>(value.substr(0,value.find('/'))));
        else if (key == "Composer") track.composer = value;
        else if (key == "duration" || (key == "Time" && track.duration == 0))
            track.duration = number<double>(value);
    }
    return result;
}
}
