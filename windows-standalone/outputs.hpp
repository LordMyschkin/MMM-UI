#pragma once

#include "third_party/picojson.h"
#include <winhttp.h>

namespace mpd {
struct Output {
    std::string id, name, plugin, command;
    int volume = -1;
    bool enabled = false, volumeAttribute = false;
};

inline std::map<std::string, int> ownToneVolumes(const std::wstring& host) {
    struct Handle {
        HINTERNET value;
        ~Handle() { if (value) WinHttpCloseHandle(value); }
    };
    Handle session{WinHttpOpen(L"MMM-UI/0.2.3", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) return {};
    WinHttpSetTimeouts(session.value, 2000, 2000, 2000, 2000);
    Handle server{WinHttpConnect(session.value, host.c_str(), 3689, 0)};
    if (!server.value) return {};
    Handle request{WinHttpOpenRequest(server.value, L"GET", L"/api/outputs", nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0)};
    if (!request.value) return {};
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    if (!WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) return {};
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
        status != 200) return {};
    std::string body;
    char buffer[4096];
    for (;;) {
        DWORD received = 0;
        if (!WinHttpReadData(request.value, buffer, sizeof buffer, &received)) return {};
        if (!received) break;
        if (body.size() + received > 1024 * 1024) return {};
        body.append(buffer, received);
    }
    picojson::value json;
    if (!picojson::parse(json, body).empty() || !json.is<picojson::object>()) return {};
    const auto& outputs = json.get("outputs");
    if (!outputs.is<picojson::array>()) return {};
    std::map<std::string, int> result;
    for (const auto& output : outputs.get<picojson::array>()) {
        if (!output.is<picojson::object>()) continue;
        const auto& name = output.get("name");
        const auto& volume = output.get("volume");
        if (!name.is<std::string>()) continue;
        const double level = volume.is<double>() ? volume.get<double>() : -1;
        auto [it, inserted] = result.emplace(name.get<std::string>(), level >= 0 && level <= 100 ? int(level) : -1);
        if (!inserted) it->second = -1;
    }
    return result;
}

inline std::vector<Output> outputs(Connection& client, const std::wstring& host) {
    auto lines = client.request("outputs");
    Lines commands;
    try { commands = client.request("commands"); } catch (const std::runtime_error&) {}
    const auto supports = [&](std::string_view command) {
        return std::find(commands.begin(), commands.end(), command) != commands.end();
    };
    std::vector<Output> rows;
    for (const auto& line : lines) {
        const auto [key, value] = field(line);
        if (key == "outputid") {
            rows.emplace_back();
            if (number<unsigned>(value, ~0u) != ~0u) rows.back().id = value;
        }
        if (rows.empty() || rows.back().id.empty()) continue;
        auto& row = rows.back();
        if (key == "outputname") row.name = value;
        else if (key == "plugin") row.plugin = value;
        else if (key == "outputenabled") row.enabled = value == "1";
        else if (key == "volume" || key == "outputvolume" || (key == "attribute" && value.starts_with("volume="))) {
            int level = number(key == "attribute" ? value.substr(7) : value, -1);
            if (level >= 0 && level <= 100) {
                row.volume = level;
                row.volumeAttribute = key == "attribute";
            }
        }
    }
    std::erase_if(rows, [](const auto& row) { return row.id.empty(); });
    bool needsFallback = false;
    std::map<std::string, int> nameCounts;
    for (auto& row : rows) {
        ++nameCounts[row.name];
        if (supports("command: outputvolume") && row.plugin != "httpd") {
            row.command = "outputvolume " + row.id;
            needsFallback |= row.volume < 0;
        } else if (row.volumeAttribute && supports("command: outputset")) {
            row.command = "outputset " + row.id + " volume";
        }
    }
    if (needsFallback) {
        const auto volumes = ownToneVolumes(host);
        for (auto& row : rows) {
            auto found = volumes.find(row.name);
            if (row.volume < 0 && !row.command.empty() && nameCounts[row.name] == 1 && found != volumes.end())
                row.volume = found->second;
        }
    }
    return rows;
}
}
